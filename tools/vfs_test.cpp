// Prueba del VFS de mods con un .afs real.
//   g++ -std=c++20 -O1 -I profiles/pes6/host tools/vfs_test.cpp \
//       profiles/pes6/host/vfs.cpp -o /tmp/vfs_test
//   /tmp/vfs_test /ruta/e_text.afs
//
// El VFS ya no usa FILE* (bionic no tiene fopencookie): la API devuelve un
// VfsFile con read/seek/tell/size y el HLE de IO lo consulta directamente.
#include <sys/stat.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <vector>

#include "vfs.hpp"

namespace fs = std::filesystem;
static int g_fail = 0;
#define CHECK(cond, msg)                                              \
    do {                                                              \
        if (!(cond)) { std::printf("FALLO: %s\n", msg); ++g_fail; }   \
        else { std::printf("ok: %s\n", msg); }                        \
    } while (0)

using VfsPtr = std::shared_ptr<psprecomp::VfsFile>;

static std::vector<std::uint8_t> read_vfs(VfsPtr f, std::uint64_t off,
                                          std::size_t n) {
    std::vector<std::uint8_t> b(n);
    if (!f || f->seek(static_cast<std::int64_t>(off), SEEK_SET) < 0) return {};
    const std::int64_t got = f->read(b.data(), n);
    if (got < 0) return {};
    b.resize(static_cast<std::size_t>(got));
    return b;
}

static std::vector<std::uint8_t> read_file(const std::string &path,
                                           std::uint64_t off, std::size_t n) {
    std::vector<std::uint8_t> b(n);
    std::FILE *f = std::fopen(path.c_str(), "rb");
    if (!f) return {};
    std::fseek(f, static_cast<long>(off), SEEK_SET);
    const std::size_t got = std::fread(b.data(), 1, n, f);
    std::fclose(f);
    b.resize(got);
    return b;
}

int main(int argc, char **argv) {
    if (argc < 2) { std::fprintf(stderr, "uso: %s fichero.afs\n", argv[0]); return 2; }
    const std::string afs = argv[1];
    const std::string stem = fs::path(afs).stem().string();
    const fs::path root = fs::temp_directory_path() / "pes6_vfs_test";
    fs::remove_all(root);

    struct stat st {};
    if (::stat(afs.c_str(), &st) != 0) {
        std::fprintf(stderr, "no existe %s\n", afs.c_str());
        return 2;
    }
    const long orig_size = static_cast<long>(st.st_size);

    // 1) Sin mods: no hay VFS (el llamante usa fopen normal).
    std::size_t rep = 99;
    VfsPtr plain = psprecomp::vfs_open_with_root(afs, root.string(), &rep);
    CHECK(!plain && rep == 0, "sin mods no se crea VFS");
    auto table = read_file(afs, 0, 0x100);
    std::uint32_t t[64];
    std::memcpy(t, table.data(), 0x100);

    // 2) Mods: entrada 1 mas grande que la original, entrada 3 mas pequena, y
    //    un mod posterior ("b") que pisa la entrada 1.
    const auto dir_a = root / "a" / "afs" / stem;
    const auto dir_b = root / "b" / "afs" / stem;
    fs::create_directories(dir_a);
    fs::create_directories(dir_b);
    const std::size_t big = std::size_t(t[2 * 1 + 1]) * 0x800 * 2 + 123;  // entrada 1 x2
    std::vector<std::uint8_t> a1(big, 0xAA), b1(0x1000 + 7, 0xBB), a3(100, 0xCC);
    std::ofstream(dir_a / "00001.bin", std::ios::binary).write((char *)a1.data(), a1.size());
    std::ofstream(dir_a / "3.dat", std::ios::binary).write((char *)a3.data(), a3.size());
    std::ofstream(dir_b / "00001.bin", std::ios::binary).write((char *)b1.data(), b1.size());
    fs::create_directories(root / "_off" / "afs" / stem);
    std::ofstream(root / "_off" / "afs" / stem / "00002.bin", std::ios::binary) << "x";

    VfsPtr v = psprecomp::vfs_open_with_root(afs, root.string(), &rep);
    CHECK(v && rep == 2, "dos entradas sustituidas (el mod _off se ignora)");
    CHECK(v && v->size() > static_cast<std::uint64_t>(orig_size), "el fichero virtual crece");

    auto vt = read_vfs(v, 0, 0x100);
    std::uint32_t nt[64];
    std::memcpy(nt, vt.data(), 0x100);
    CHECK(nt[0] == t[0] && nt[1] == t[1], "entrada 0 intacta en la tabla");
    CHECK(nt[4] == t[4] && nt[5] == t[5], "entrada 2 intacta en la tabla");
    CHECK(nt[2] * 0x800ull >= std::uint64_t(orig_size), "entrada 1 reubicada tras el final original");
    CHECK(nt[3] == (0x1000 + 7 + 0x7FF) / 0x800, "entrada 1: el mod 'b' gana (2 bloques)");
    CHECK(nt[7] == 1, "entrada 3: 1 bloque");

    auto e1 = read_vfs(v, std::uint64_t(nt[2]) * 0x800, nt[3] * 0x800);
    bool ok1 = e1.size() == nt[3] * 0x800u;
    for (std::size_t i = 0; ok1 && i < e1.size(); ++i) {
        const std::uint8_t want = i < b1.size() ? 0xBB : 0x00;
        if (e1[i] != want) ok1 = false;
    }
    CHECK(ok1, "contenido de la entrada 1 = mod b + relleno de ceros");
    auto e3 = read_vfs(v, std::uint64_t(nt[6]) * 0x800, 0x800);
    CHECK(e3.size() == 0x800 && e3[0] == 0xCC && e3[99] == 0xCC && e3[100] == 0,
          "entrada 3 = mod a + relleno");

    // 3) Una entrada no sustituida es identica byte a byte (entrada 2).
    auto o2 = read_file(afs, std::uint64_t(t[4]) * 0x800, t[5] * 0x800);
    auto v2 = read_vfs(v, std::uint64_t(nt[4]) * 0x800, nt[5] * 0x800);
    CHECK(!o2.empty() && o2 == v2, "entrada 2 identica a la original");

    // 4) Lecturas cruzando segmentos y seek relativo/final.
    const std::uint64_t tbl = std::uint64_t(t[0]) * 0x800;
    auto cross_o = read_file(afs, tbl - 64, 256);
    auto cross_v = read_vfs(v, tbl - 64, 256);
    CHECK(cross_o.size() == 256 && cross_o.size() == cross_v.size() &&
              std::memcmp(cross_o.data() + 64, cross_v.data() + 64, 192) == 0,
          "lectura que cruza tabla/datos coincide fuera de la tabla");
    CHECK(v->seek(-16, SEEK_END) == static_cast<std::int64_t>(v->size()) - 16,
          "seek desde el final");
    char tail[32];
    CHECK(v->read(tail, 32) == 16, "lectura al final devuelve solo lo que queda");

    fs::remove_all(root);
    std::printf(g_fail ? "\n%d fallos\n" : "\ntodo correcto\n", g_fail);
    return g_fail ? 1 : 0;
}

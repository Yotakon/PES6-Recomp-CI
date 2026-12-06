// Test de humo de input_script (sin CMake):
//
//   g++ -std=c++20 -O1 -Wall -Wextra -o build/input_script_test \
//       profiles/pes6/host/input_script_test.cpp profiles/pes6/host/input_script.cpp
//   ./build/input_script_test
//
// Cubre: comentarios, `dispatch` opcional, hex/decimal, evento anterior al
// primero (reposo), dispatches intermedios, consulta hacia atras, reset,
// fichero inexistente, linea invalida y fichero sin eventos.

#include "input_script.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

namespace {

int g_failures = 0;

void check(bool ok, const char *what, int line) {
    if (!ok) {
        std::fprintf(stderr, "FALLO linea %d: %s\n", line, what);
        ++g_failures;
    }
}

#define CHECK(cond) check((cond), #cond, __LINE__)

struct Pad {
    std::uint32_t buttons = 0;
    std::uint8_t lx = 0;
    std::uint8_t ly = 0;
};

Pad apply(std::uint64_t dispatch) {
    Pad pad;
    pes6_input_apply(dispatch, &pad.buttons, &pad.lx, &pad.ly);
    return pad;
}

bool same(const Pad &pad, std::uint32_t buttons, std::uint8_t lx, std::uint8_t ly) {
    return pad.buttons == buttons && pad.lx == lx && pad.ly == ly;
}

std::filesystem::path write(const std::string &name, const std::string &body) {
    std::filesystem::path dir;
    try {
        dir = std::filesystem::temp_directory_path();
    } catch (...) {
        dir = std::filesystem::current_path();
    }
    const std::filesystem::path path = dir / name;
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file << body;
    return path;
}

void test_valid_script() {
    const std::string body =
        "# guion de prueba: START, cruz+abajo, cruz+derecha\n"
        "\n"
        "dispatch 1000 0x0008 128 128   # START\n"
        "2000 0x4000 128 200            # CROSS + analogico abajo\n"
        "3000 16384 200 128             # CROSS en decimal + derecha\n";
    const std::filesystem::path path = write("pes6_input_script_test.txt", body);

    CHECK(pes6_input_load(path.string().c_str()));
    CHECK(pes6_input_loaded());
    CHECK(pes6_input_event_count() == 3u);

    CHECK(same(apply(0), 0, 128, 128));
    CHECK(pes6_input_active_index() == -1);
    CHECK(same(apply(999), 0, 128, 128));
    CHECK(same(apply(1000), 0x0008, 128, 128));
    CHECK(pes6_input_active_index() == 0);
    CHECK(same(apply(1500), 0x0008, 128, 128));
    CHECK(same(apply(1999), 0x0008, 128, 128));
    CHECK(same(apply(2000), 0x4000, 128, 200));
    CHECK(pes6_input_active_index() == 1);
    CHECK(same(apply(2999), 0x4000, 128, 200));
    CHECK(same(apply(3000), 0x4000, 200, 128));
    CHECK(pes6_input_active_index() == 2);
    CHECK(same(apply(1000000000ull), 0x4000, 200, 128));
    // Consulta hacia atras: el guion no es un cursor de un solo sentido.
    CHECK(same(apply(1500), 0x0008, 128, 128));
    CHECK(pes6_input_active_index() == 0);

    pes6_input_reset();
    CHECK(!pes6_input_loaded());
    CHECK(pes6_input_event_count() == 0u);
    CHECK(same(apply(2000), 0, 128, 128));
    CHECK(pes6_input_active_index() == -1);

    std::filesystem::remove(path);
}

void test_same_dispatch_last_wins() {
    const std::string body =
        "100 0x0010 128 0\n"
        "100 0x0040 128 255   # misma marca: gana esta\n";
    const std::filesystem::path path = write("pes6_input_script_dup.txt", body);
    CHECK(pes6_input_load(path.string().c_str()));
    CHECK(same(apply(100), 0x0040, 128, 255));
    CHECK(same(apply(99), 0, 128, 128));
    pes6_input_reset();
    std::filesystem::remove(path);
}

void test_bad_inputs() {
    CHECK(!pes6_input_load(nullptr));
    CHECK(!pes6_input_loaded());
    CHECK(!pes6_input_load(""));
    CHECK(!pes6_input_load("/ruta/que/no/existe/pes6.txt"));

    const std::filesystem::path invalid =
        write("pes6_input_script_invalid.txt", "10 0x4000 300 128\n");
    CHECK(!pes6_input_load(invalid.string().c_str()));
    CHECK(!pes6_input_loaded());
    CHECK(same(apply(10), 0, 128, 128));
    std::filesystem::remove(invalid);

    const std::filesystem::path empty =
        write("pes6_input_script_empty.txt", "# solo comentarios\n\n");
    CHECK(!pes6_input_load(empty.string().c_str()));
    CHECK(!pes6_input_loaded());
    std::filesystem::remove(empty);

    const std::filesystem::path extra =
        write("pes6_input_script_extra.txt", "10 0x4000 128 128 7\n");
    CHECK(!pes6_input_load(extra.string().c_str()));
    std::filesystem::remove(extra);
}

}  // namespace

int main() {
    test_valid_script();
    test_same_dispatch_last_wins();
    test_bad_inputs();
    if (g_failures != 0) {
        std::fprintf(stderr, "%d comprobaciones fallidas\n", g_failures);
        return 1;
    }
    std::printf("input_script_test: OK\n");
    return 0;
}

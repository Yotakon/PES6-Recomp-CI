// Prueba de src/ge/ge_list.cpp con listas sinteticas.
//
//   ge_list_test
//
// No necesita el ELF ni la ISO: valida el recorrido, la clasificacion de
// punteros, la longitud estimada desde `stall` y el volcado a fichero. Se
// compila como target `ge_list_test` (perfil pes6) o a mano:
//   c++ -std=gnu++20 -O0 -Isrc tools/ge_list_test.cpp src/ge/ge_list.cpp -o /tmp/ge_list_test
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <vector>

#include "ge/ge_list.hpp"

namespace {

int failures = 0;

void check(bool ok, const char *what) {
    std::printf("%s %s\n", ok ? "ok" : "FALLO", what);
    if (!ok) ++failures;
}

}  // namespace

int main() {
    // Lista de 6 palabras: comando, punteros a RAM/VRAM, cero y dato suelto.
    const std::vector<std::uint32_t> words = {0x0C000000u, 0x08804000u, 0x04000000u,
                                              0x00000000u, 0x12345678u, 0x0C000000u};
    const auto *bytes = reinterpret_cast<const std::uint8_t *>(words.data());

    const auto stats = pes6::ge::scan(bytes, words.size() * 4u);
    check(stats.words == 6u, "6 palabras");
    check(stats.zero_words == 1u, "1 cero");
    check(stats.ram_pointers == 1u, "1 puntero a RAM");
    check(stats.vram_pointers == 1u, "1 puntero a VRAM");
    check(stats.high_byte[0x0C] == 2u, "dos comandos con byte alto 0C");
    check(stats.first == 0x0C000000u && stats.last == 0x0C000000u, "extremos");
    check(stats.json(24).find("\"vram_ptrs\":1") != std::string::npos,
          "json con contadores");

    // Longitud desde stall: stall dentro de la lista manda.
    check(pes6::ge::guess_length(0x08804000u, 0x08804010u) == 16u, "stall fija 16 B");
    check(pes6::ge::guess_length(0x08804000u, 0u) == 0x10000u, "sin stall: maximo");
    check(pes6::ge::guess_length(0x08804000u, 0x0A100000u) == 0x10000u,
          "stall fuera de rango: maximo");

    // Volcado y relectura.
    const auto dir = std::filesystem::temp_directory_path() / "pes6_ge_list_test";
    std::filesystem::remove_all(dir);
    std::string path;
    const auto dumped =
        pes6::ge::dump_to_file(bytes, words.size() * 4u, dir.string(), 7u, &path);
    check(dumped == 6u, "volcado de 6 palabras");
    check(std::filesystem::file_size(path) == 24u, "24 bytes en disco");
    check(path.find("list_0007.bin") != std::string::npos, "nombre list_0007.bin");
    std::filesystem::remove_all(dir);

    std::printf("%s\n", failures == 0 ? "ge_list_test OK" : "ge_list_test con fallos");
    return failures == 0 ? 0 : 1;
}

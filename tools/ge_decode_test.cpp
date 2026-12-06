// Prueba de src/ge/ge_decode.cpp.
//
//   ge_decode_test [lista.bin ...]
//
// Sin argumentos valida listas sinteticas. Con ficheros (los volcados de
// PES6_GE_DUMP o del oraculo) comprueba que cada lista se descompone en
// comandos de una palabra y termina exactamente en 0x0C/0x0D, sin sobrar
// palabras: es la prueba de que la regla de longitud unica es la correcta.
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <vector>

#include "ge/ge_decode.hpp"

namespace {

int failures = 0;

void check(bool ok, const char *what) {
    std::printf("%s %s\n", ok ? "ok" : "FALLO", what);
    if (!ok) ++failures;
}

std::vector<std::uint8_t> read_file(const char *path) {
    std::ifstream in(path, std::ios::binary);
    return std::vector<std::uint8_t>(std::istreambuf_iterator<char>(in),
                                     std::istreambuf_iterator<char>());
}

}  // namespace

int main(int argc, char **argv) {
    const std::uint32_t synthetic[] = {0x00000001u, 0x36000010u, 0x9C00ABCDu,
                                       0x0F000000u, 0x0C000000u};
    const auto *bytes = reinterpret_cast<const std::uint8_t *>(synthetic);
    const auto list = pes6::ge::decode(bytes, sizeof synthetic);
    check(list.commands.size() == 4u, "4 comandos antes del terminador (incluye ret)");
    check(list.termination == pes6::ge::Termination::Finish, "termina en finish");
    check(list.words_read == 5u && !list.truncated, "consume 5 palabras");
    check(list.commands[1].opcode == 0x36 && list.commands[1].imm == 0x10u,
          "opcode e inmediato separados");
    check(pes6::ge::histogram_json(list).find("\"addr28_hi\":1") != std::string::npos,
          "histograma con addr28_hi");

    const std::uint32_t open[] = {0x00000001u, 0x36000010u};
    const auto truncated = pes6::ge::decode(
        reinterpret_cast<const std::uint8_t *>(open), sizeof open);
    check(truncated.truncated && truncated.termination == pes6::ge::Termination::None,
          "lista sin terminador se marca truncada");

    for (int i = 1; i < argc; ++i) {
        const auto data = read_file(argv[i]);
        if (data.empty()) {
            std::printf("FALLO %s vacio o ilegible\n", argv[i]);
            ++failures;
            continue;
        }
        const auto decoded = pes6::ge::decode(data.data(), data.size());
        std::printf("%s: %s\n  %s\n", argv[i],
                    decoded.termination == pes6::ge::Termination::Finish ? "FINISH"
                    : decoded.termination == pes6::ge::Termination::End ? "END"
                    : "SIN TERMINADOR",
                    pes6::ge::histogram_json(decoded).c_str());
        if (decoded.words_read != decoded.words_given || decoded.truncated) {
            std::printf("  FALLO: %zu de %zu palabras consumidas\n",
                        decoded.words_read, decoded.words_given);
            ++failures;
        }
    }

    std::printf("%s\n", failures == 0 ? "ge_decode_test OK" : "ge_decode_test con fallos");
    return failures == 0 ? 0 : 1;
}

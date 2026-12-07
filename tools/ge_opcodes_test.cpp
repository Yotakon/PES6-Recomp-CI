// Prueba del catalogo de opcodes (src/ge/ge_opcodes.cpp).
//
//   ge_opcodes_test [lista.bin ...]
//
// Sin argumentos valida las entradas conocidas y el valor por defecto. Con
// volcados comprueba que todos los opcodes usados tienen tamano 1 (la regla
// medida) y resume cuantos siguen sin papel asignado.
#include <cstdio>
#include <fstream>
#include <string>
#include <iterator>
#include <vector>

#include "ge/ge_decode.hpp"
#include "ge/ge_opcodes.hpp"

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
    using pes6::ge::OpcodeRole;
    const auto &call = pes6::ge::opcode_info(0x08);
    check(call.role == OpcodeRole::Control && call.words == 1 &&
              std::string(call.name) == "call", "0x08 call");
    const auto &finish = pes6::ge::opcode_info(0x0C);
    check(finish.role == OpcodeRole::Control && finish.words == 1, "0x0C finish");
    const auto &addr = pes6::ge::opcode_info(0x9C);
    check(addr.role == OpcodeRole::Address && addr.words == 1, "0x9C direccion");
    const auto &color = pes6::ge::opcode_info(0xE2);
    check(color.role == OpcodeRole::Color && color.words == 1, "0xE2 color");
    const auto &flt = pes6::ge::opcode_info(0x48);
    check(flt.role == OpcodeRole::Float && flt.words == 1, "0x48 float");
    const auto &unknown = pes6::ge::opcode_info(0x77);
    check(unknown.role == OpcodeRole::Unknown && unknown.words == 1 &&
              std::string(unknown.name) == "cmd_77", "opcode no catalogado");

    for (int i = 1; i < argc; ++i) {
        const auto data = read_file(argv[i]);
        if (data.empty()) {
            std::printf("FALLO %s ilegible\n", argv[i]);
            ++failures;
            continue;
        }
        const auto decoded = pes6::ge::decode(data.data(), data.size());
        int unknown = 0;
        bool sizes_ok = true;
        for (const auto &command : decoded.commands) {
            const auto &info = pes6::ge::opcode_info(command.opcode);
            if (info.words != 1) sizes_ok = false;
            if (info.role == OpcodeRole::Unknown) ++unknown;
        }
        std::printf("%s: %zu comandos, %d sin papel, tamanos=%s\n", argv[i],
                    decoded.commands.size(), unknown, sizes_ok ? "ok" : "MAL");
        if (!sizes_ok) ++failures;
    }

    std::printf("%s\n", failures == 0 ? "ge_opcodes_test OK" : "ge_opcodes_test con fallos");
    return failures == 0 ? 0 : 1;
}

#include "ge/ge_opcodes.hpp"

#include <array>
#include <cstdio>

namespace pes6::ge {
namespace {

struct Entry {
    const char *name;
    OpcodeRole role;
    const char *evidence;
};

// Solo lo que tiene evidencia medida. El resto cae en el valor por defecto
// (tamano 1, rol Unknown) que es correcto para todas las listas volcadas.
constexpr std::array<Entry, 256> make_known() {
    std::array<Entry, 256> t{};
    t[0x00] = {"cmd_00", OpcodeRole::Data, "5.9 % de comandos; inmediatos 0x40, 0x80..."};
    t[0x01] = {"cmd_01", OpcodeRole::Data, "bloques con paso 0x40 (0x100040, 0x100080)"};
    t[0x08] = {"call", OpcodeRole::Control, "0x9D7988 -> sublista en 0x089D7988"};
    t[0x0C] = {"finish", OpcodeRole::Control, "terminador de las cuatro listas"};
    t[0x0D] = {"end", OpcodeRole::Control, "terminador con interrupcion"};
    t[0x0F] = {"ret", OpcodeRole::Control, "antes del finish en listas con call"};
    t[0x10] = {"flag_10", OpcodeRole::State, "0x080000 constante en todas las listas"};
    t[0x12] = {"reg_12", OpcodeRole::State, "0x1280011C identica en boot y oraculo"};
    t[0x36] = {"reg_36", OpcodeRole::State, "0x001010 vs 0x000000"};
    t[0x42] = {"reg_42", OpcodeRole::State, "0x437000 vs 0x430000"};
    t[0x48] = {"f_48", OpcodeRole::Float, "0x3F8000 = 1.0f (24 bits)"};
    t[0x49] = {"f_49", OpcodeRole::Float, "0x3F8000 = 1.0f (24 bits)"};
    t[0x5B] = {"f_5B", OpcodeRole::Float, "float de 24 bits detectado en el catalogo"};
    t[0x9C] = {"addr28_hi", OpcodeRole::Address, "0x9C | (x>>24 & 0xF)<<16 | y"};
    t[0x9D] = {"addr28_lo", OpcodeRole::Address, "0x9D | (x & 0xFFFFFF)"};
    t[0x9E] = {"addr_lo24", OpcodeRole::Address, "0x9E | (a0 & 0xFFFFFF), a0 en unidades de 256 B"};
    t[0x9F] = {"addr_hi_sz", OpcodeRole::Address, "0x9F | (a0>>24 & 0xF)<<16 | a1 (tamano)"};
    t[0xD2] = {"reg_d2", OpcodeRole::State, "0xD2 | a[+36]"};
    t[0xD3] = {"mode_d3", OpcodeRole::State, "0xD3000001 | campos<<8..10"};
    t[0xE2] = {"color0", OpcodeRole::Color, "0xE2 | RGBA4444 (cuatro campos de 4 bits)"};
    t[0xE3] = {"color1", OpcodeRole::Color, "0xE3 | RGBA4444"};
    t[0xE4] = {"color2", OpcodeRole::Color, "0xE4 | RGBA4444"};
    t[0xE5] = {"color3", OpcodeRole::Color, "0xE5 | RGBA4444"};
    return t;
}

constexpr auto kKnown = make_known();

constexpr std::array<OpcodeInfo, 256> make_table() {
    std::array<OpcodeInfo, 256> table{};
    for (int i = 0; i < 256; ++i) {
        table[i].name = kKnown[i].name;
        table[i].words = 1;
        table[i].role = kKnown[i].role;
        table[i].evidence = kKnown[i].evidence;
        if (table[i].name == nullptr) table[i].name = nullptr;  // rellenado abajo
    }
    return table;
}

std::array<OpcodeInfo, 256> build_table() {
    auto table = make_table();
    static char generic[256][8];
    for (int i = 0; i < 256; ++i) {
        if (table[i].name == nullptr) {
            std::snprintf(generic[i], sizeof generic[i], "cmd_%02X", i);
            table[i].name = generic[i];
            table[i].role = OpcodeRole::Unknown;
            table[i].evidence = "";
        }
    }
    return table;
}

}  // namespace

const OpcodeInfo &opcode_info(std::uint8_t opcode) {
    static const std::array<OpcodeInfo, 256> table = build_table();
    return table[opcode];
}

const char *opcode_name(std::uint8_t opcode) { return opcode_info(opcode).name; }

}  // namespace pes6::ge

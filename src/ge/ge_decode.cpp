#include "ge/ge_decode.hpp"

#include <cstdio>
#include <sstream>

namespace pes6::ge {
namespace {

constexpr std::uint8_t kFinish = 0x0C;
constexpr std::uint8_t kEnd = 0x0D;

std::uint32_t load_le32(const std::uint8_t *p) {
    return static_cast<std::uint32_t>(p[0]) |
           (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) |
           (static_cast<std::uint32_t>(p[3]) << 24);
}

}  // namespace

DecodedList decode(const std::uint8_t *data, std::size_t length) {
    DecodedList out;
    if (data == nullptr) return out;
    out.words_given = length / 4u;
    for (std::size_t i = 0; i < out.words_given; ++i) {
        const std::uint32_t raw = load_le32(data + i * 4u);
        const std::uint8_t opcode = static_cast<std::uint8_t>(raw >> 24);
        if (opcode == kFinish || opcode == kEnd) {
            out.termination = opcode == kFinish ? Termination::Finish : Termination::End;
            out.words_read = i + 1u;
            return out;
        }
        out.commands.push_back({opcode, raw & 0x00FFFFFFu, raw, i});
    }
    out.truncated = true;
    out.words_read = out.words_given;
    return out;
}

std::string histogram_json(const DecodedList &list) {
    std::map<std::uint32_t, std::uint32_t> counts;
    for (const auto &command : list.commands) ++counts[command.opcode];
    std::ostringstream os;
    os << "{\"commands\":" << list.commands.size()
       << ",\"words_read\":" << list.words_read
       << ",\"termination\":\""
       << (list.termination == Termination::Finish ? "finish"
           : list.termination == Termination::End ? "end" : "none")
       << "\",\"truncated\":" << (list.truncated ? "true" : "false")
       << ",\"opcodes\":{";
    bool first = true;
    for (const auto &entry : counts) {
        if (!first) os << ',';
        first = false;
        os << '"' << opcode_name(static_cast<std::uint8_t>(entry.first))
           << "\":" << entry.second;
    }
    os << "}}";
    return os.str();
}

const char *opcode_name(std::uint8_t opcode) {
    switch (opcode) {
        case 0x00: return "cmd_00";      // con inmediato: no es nop
        case 0x08: return "call";        // salto a sublista (dir. 24 bits)
        case 0x0C: return "finish";
        case 0x0D: return "end";
        case 0x0F: return "ret";
        case 0x9C: return "addr28_hi";   // nibble alto de una direccion
        case 0x9D: return "addr28_lo";   // 24 bits bajos
        case 0x9E: return "addr_lo24";   // direccion >> 8
        case 0x9F: return "addr_hi_sz";  // nibble alto + tamano
        case 0xD2: return "reg_d2";
        case 0xD3: return "mode_d3";
        case 0xE2: return "color0";
        case 0xE3: return "color1";
        case 0xE4: return "color2";
        case 0xE5: return "color3";
        default: break;
    }
    static char names[256][8];
    static bool ready = false;
    if (!ready) {
        for (int i = 0; i < 256; ++i) std::snprintf(names[i], sizeof names[i], "cmd_%02X", i);
        ready = true;
    }
    return names[opcode];
}

}  // namespace pes6::ge

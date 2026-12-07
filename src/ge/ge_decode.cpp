#include "ge/ge_decode.hpp"

#include "ge/ge_opcodes.hpp"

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

}  // namespace pes6::ge

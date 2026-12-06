#include "ge/ge_state.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <sstream>
#include <utility>
#include <vector>

namespace pes6::ge {
namespace {

// Opcodes de control de flujo segun docs/GE_OPCODES.md (evidencia del propio
// juego). No se sigue ninguna sublista: solo se cuentan.
constexpr std::uint8_t kOpVertexAddress = 0x01;
constexpr std::uint8_t kOpPrim = 0x04;
constexpr std::uint8_t kOpJump = 0x08;  // medido: salta por encima de datos
constexpr std::uint8_t kOpFinish = 0x0C;
constexpr std::uint8_t kOpEnd = 0x0D;
constexpr std::uint8_t kOpRet = 0x0F;

std::uint64_t g_global_opcodes[256]{};
std::uint64_t g_global_commands = 0;
std::uint64_t g_global_prim = 0;
std::uint64_t g_global_vertices = 0;

void append_histogram(std::ostringstream &os, const std::uint64_t *hist,
                      std::size_t cap) {
    std::vector<std::pair<std::uint8_t, std::uint64_t>> entries;
    entries.reserve(256);
    for (std::size_t i = 0; i < 256; ++i) {
        if (hist[i] != 0u) entries.emplace_back(static_cast<std::uint8_t>(i), hist[i]);
    }
    std::sort(entries.begin(), entries.end(),
              [](const auto &a, const auto &b) {
                  if (a.second != b.second) return a.second > b.second;
                  return a.first < b.first;
              });
    const std::size_t shown = std::min(cap, entries.size());
    char key[4];
    os << '{';
    for (std::size_t i = 0; i < shown; ++i) {
        if (i != 0u) os << ',';
        std::snprintf(key, sizeof key, "%02X", entries[i].first);
        os << '"' << key << "\":" << entries[i].second;
    }
    os << '}';
    os << ",\"opcodes_more\":" << (entries.size() - shown);
}

}  // namespace

void ge_state_reset(GeState &state) {
    state = GeState{};
}

void ge_state_begin_list(GeState &state) {
    state.prim_count = 0;
    state.prim_vertices = 0;
    state.prim_types[0] = state.prim_types[1] = state.prim_types[2] = 0;
    state.prim_types[3] = state.prim_types[4] = state.prim_types[5] = 0;
    state.prim_types[6] = state.prim_types[7] = 0;
    state.commands = 0;
    state.vaddr_commands = 0;
    state.call_count = 0;
    state.ret_count = 0;
    state.finish_count = 0;
    state.end_count = 0;
    for (auto &count : state.opcodes) count = 0;
}

void ge_state_apply_command(GeState &state, std::uint32_t word) {
    const std::uint8_t opcode = static_cast<std::uint8_t>(word >> 24);
    const std::uint32_t imm = word & 0x00FFFFFFu;
    state.regs[opcode] = imm;
    ++state.commands;
    ++state.opcodes[opcode];
    ++g_global_commands;
    ++g_global_opcodes[opcode];

    switch (opcode) {
    case kOpVertexAddress:
        ++state.vaddr_commands;
        break;
    case kOpPrim: {
        // Medido en las listas del arranque: tipo en bits 16-18 y vertices en
        // bits 0-15 (0x04060010 = tipo 6, 16 vertices = un rectangulo).
        const std::uint32_t type = (imm >> 16) & 0x7u;
        const std::uint32_t count = imm & 0xFFFFu;
        ++state.prim_count;
        state.prim_vertices += count;
        ++state.prim_types[type];
        ++g_global_prim;
        g_global_vertices += count;
        break;
    }
    case kOpJump:
        ++state.call_count;
        break;
    case kOpFinish:
        ++state.finish_count;
        break;
    case kOpEnd:
        ++state.end_count;
        break;
    case kOpRet:
        ++state.ret_count;
        break;
    default:
        break;
    }
}

void ge_state_apply_list(GeState &state, const DecodedList &list) {
    for (const auto &command : list.commands) {
        ge_state_apply_command(state, command.raw);
    }
    if (list.termination == Termination::Finish) {
        ge_state_apply_command(state, 0x0C000000u);
    } else if (list.termination == Termination::End) {
        ge_state_apply_command(state, 0x0D000000u);
    }
}

void ge_state_global_reset() {
    for (auto &count : g_global_opcodes) count = 0;
    g_global_commands = 0;
    g_global_prim = 0;
    g_global_vertices = 0;
}

std::uint64_t ge_state_global_commands() { return g_global_commands; }

std::uint64_t ge_state_global_prim() { return g_global_prim; }

std::uint64_t ge_state_global_vertices() { return g_global_vertices; }

std::uint64_t ge_state_global_opcode(std::uint8_t opcode) {
    return g_global_opcodes[opcode];
}

std::string ge_state_summary(const GeState &state) {
    std::ostringstream os;
    os << "{\"commands\":" << state.commands
       << ",\"prim\":" << state.prim_count
       << ",\"vertices\":" << state.prim_vertices << ",\"prim_types\":{";
    bool first = true;
    for (std::size_t type = 0; type < 8; ++type) {
        if (state.prim_types[type] == 0u) continue;
        if (!first) os << ',';
        first = false;
        os << '"' << type << "\":" << state.prim_types[type];
    }
    os << "},\"vaddr\":" << state.vaddr_commands
       << ",\"calls\":" << state.call_count
       << ",\"rets\":" << state.ret_count
       << ",\"finishes\":" << state.finish_count
       << ",\"ends\":" << state.end_count << ",\"opcodes\":";
    append_histogram(os, state.opcodes, 12u);
    os << '}';
    return os.str();
}

std::string ge_state_global_summary() {
    std::ostringstream os;
    os << "{\"commands\":" << g_global_commands
       << ",\"prim\":" << g_global_prim
       << ",\"vertices\":" << g_global_vertices << ",\"opcodes\":";
    append_histogram(os, g_global_opcodes, 24u);
    os << '}';
    return os.str();
}

}  // namespace pes6::ge

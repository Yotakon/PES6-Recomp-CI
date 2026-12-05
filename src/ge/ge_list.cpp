#include "ge/ge_list.hpp"

#include <cstdio>
#include <filesystem>
#include <sstream>

namespace pes6::ge {
namespace {

constexpr std::uint32_t kRamBase = 0x08800000u;
constexpr std::uint32_t kRamTop = 0x0A000000u;
constexpr std::uint32_t kVramBase = 0x04000000u;
constexpr std::uint32_t kVramSpan = 0x00200000u;

std::uint32_t load_le32(const std::uint8_t *p) {
    return static_cast<std::uint32_t>(p[0]) |
           (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) |
           (static_cast<std::uint32_t>(p[3]) << 24);
}

}  // namespace

ListStats scan(const std::uint8_t *data, std::size_t length) {
    ListStats stats;
    if (data == nullptr || length < 4u) return stats;
    const std::size_t words = length / 4u;
    stats.words = static_cast<std::uint32_t>(words);
    stats.first = load_le32(data);
    for (std::size_t i = 0; i < words; ++i) {
        const std::uint32_t w = load_le32(data + i * 4u);
        stats.last = w;
        ++stats.high_byte[w >> 24];
        if (w == 0u) {
            ++stats.zero_words;
        } else if (w >= kRamBase && w < kRamTop) {
            ++stats.ram_pointers;
        } else if (w >= kVramBase && w < kVramBase + kVramSpan) {
            ++stats.vram_pointers;
        }
    }
    return stats;
}

std::string ListStats::json(std::uint32_t length_bytes) const {
    std::ostringstream os;
    os << "{\"bytes\":" << length_bytes << ",\"words\":" << words
       << ",\"first\":\"0x" << std::hex << first << "\",\"last\":\"0x" << last
       << "\",\"zero\":" << std::dec << zero_words
       << ",\"ram_ptrs\":" << ram_pointers << ",\"vram_ptrs\":" << vram_pointers
       << ",\"high_byte\":{";
    bool first_entry = true;
    for (std::uint32_t id = 0; id < 256u; ++id) {
        if (high_byte[id] == 0u) continue;
        if (!first_entry) os << ',';
        first_entry = false;
        os << '"' << std::hex << id << std::dec << "\":" << high_byte[id];
    }
    os << "}}";
    return os.str();
}

std::size_t dump_to_file(const std::uint8_t *data, std::size_t length,
                         const std::string &dir, unsigned index,
                         std::string *out_path) {
    if (data == nullptr || length < 4u) return 0u;
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    char name[64];
    std::snprintf(name, sizeof name, "list_%04u.bin", index);
    const auto path = std::filesystem::path(dir) / name;
    FILE *f = std::fopen(path.string().c_str(), "wb");
    if (f == nullptr) return 0u;
    const std::size_t words = length / 4u;
    std::fwrite(data, 4u, words, f);
    std::fclose(f);
    if (out_path != nullptr) *out_path = path.string();
    return words;
}

std::size_t guess_length(std::uint32_t start, std::uint32_t stall,
                         std::size_t max_len) {
    if (stall > start && stall - start >= 4u &&
        static_cast<std::size_t>(stall - start) <= max_len) {
        return static_cast<std::size_t>(stall - start);
    }
    return max_len;
}

}  // namespace pes6::ge

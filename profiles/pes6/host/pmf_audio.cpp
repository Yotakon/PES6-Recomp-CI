#include "pmf_audio.hpp"

#include <cstring>

#include "atrac_decoder.hpp"

namespace psprecomp {
namespace {

void put16(std::vector<std::uint8_t> &b, std::uint16_t v) {
    b.push_back(std::uint8_t(v));
    b.push_back(std::uint8_t(v >> 8));
}
void put32(std::vector<std::uint8_t> &b, std::uint32_t v) {
    put16(b, std::uint16_t(v));
    put16(b, std::uint16_t(v >> 16));
}
void tag(std::vector<std::uint8_t> &b, const char *t) { b.insert(b.end(), t, t + 4); }

}  // namespace

bool pmf_decode_atrac(const std::uint8_t *blocks, std::size_t count,
                      std::size_t block_size, std::vector<std::int16_t> &pcm) {
    pcm.clear();
    if (!blocks || count == 0 || block_size != atrac::kBlockAlign) return false;

    // RIFF sintetico para reutilizar atrac::Stream (WAVE_FORMAT_EXTENSIBLE
    // ATRAC3+, 44,1 kHz estereo, bloques de 744 B).
    static const std::uint8_t kGuid[16] = {0xBF, 0xAA, 0x23, 0xE9, 0x58, 0xCB, 0x71, 0x44,
                                           0xA1, 0x19, 0xFF, 0xFA, 0x01, 0xE4, 0xCE, 0x62};
    const std::uint32_t data_bytes = static_cast<std::uint32_t>(count * block_size);
    const std::uint32_t samples = static_cast<std::uint32_t>(count * atrac::kFramesPerBlock) - 0x170u;
    std::vector<std::uint8_t> riff;
    riff.reserve(data_bytes + 128);
    tag(riff, "RIFF");
    put32(riff, 4 + (8 + 40) + (8 + 8) + (8 + data_bytes));
    tag(riff, "WAVE");
    tag(riff, "fmt ");
    put32(riff, 40);
    put16(riff, 0xFFFE);
    put16(riff, 2);
    put32(riff, atrac::kSampleRate);
    put32(riff, static_cast<std::uint32_t>(block_size * atrac::kSampleRate / atrac::kFramesPerBlock));
    put16(riff, static_cast<std::uint16_t>(block_size));
    put16(riff, 0);          // bits por muestra
    put16(riff, 22);         // cbSize
    put16(riff, 0);          // bits validos
    put32(riff, 3);          // mascara de canales (L,R)
    riff.insert(riff.end(), kGuid, kGuid + 16);
    tag(riff, "fact");
    put32(riff, 8);
    put32(riff, samples);
    put32(riff, 0);
    tag(riff, "data");
    put32(riff, data_bytes);
    const std::size_t data_offset = riff.size();
    riff.insert(riff.end(), blocks, blocks + data_bytes);

    atrac::Stream stream;
    if (!stream.open(riff.data(), riff.size())) return false;
    const std::uint8_t *frames = riff.data() + data_offset;
    std::int16_t out[atrac::kFramesPerBlock * 2];
    pcm.reserve(std::size_t(samples) * 2u);
    bool end = false;
    std::size_t guard = count + 8;
    while (!end && guard--) {
        const std::size_t got = stream.decode(frames, data_bytes, out, atrac::kFramesPerBlock, end);
        if (got == 0) break;
        pcm.insert(pcm.end(), out, out + got * 2u);
    }
    return !pcm.empty();
}

}  // namespace psprecomp

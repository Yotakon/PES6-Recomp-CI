#include "ge/ge_formats.hpp"

namespace pes6::ge {
namespace {

std::uint8_t expand5(std::uint32_t v) {
    return static_cast<std::uint8_t>((v << 3) | (v >> 2));
}

std::uint8_t expand4(std::uint32_t v) {
    return static_cast<std::uint8_t>((v << 4) | v);
}

}  // namespace

void decode16(std::uint16_t value, PixelFormat format, std::uint8_t out[4]) {
    switch (format) {
        case PixelFormat::Psm5650: {
            const std::uint32_t r = (value >> 11) & 0x1F;
            const std::uint32_t g = (value >> 5) & 0x3F;
            const std::uint32_t b = value & 0x1F;
            out[0] = expand5(r);
            out[1] = static_cast<std::uint8_t>((g << 2) | (g >> 4));
            out[2] = expand5(b);
            out[3] = 255;
            return;
        }
        case PixelFormat::Psm5551: {
            const std::uint32_t r = value & 0x1F;
            const std::uint32_t g = (value >> 5) & 0x1F;
            const std::uint32_t b = (value >> 10) & 0x1F;
            out[0] = expand5(r);
            out[1] = expand5(g);
            out[2] = expand5(b);
            out[3] = (value & 0x8000) ? 255 : 0;
            return;
        }
        case PixelFormat::Psm4444: {
            out[0] = expand4((value >> 12) & 0xF);
            out[1] = expand4((value >> 8) & 0xF);
            out[2] = expand4((value >> 4) & 0xF);
            out[3] = expand4(value & 0xF);
            return;
        }
        case PixelFormat::Psm8888:
            decode32(value, out);
            return;
    }
}

void decode32(std::uint32_t value, std::uint8_t out[4]) {
    out[0] = static_cast<std::uint8_t>(value & 0xFF);
    out[1] = static_cast<std::uint8_t>((value >> 8) & 0xFF);
    out[2] = static_cast<std::uint8_t>((value >> 16) & 0xFF);
    out[3] = static_cast<std::uint8_t>((value >> 24) & 0xFF);
}

std::size_t swizzle_offset(std::uint32_t x, std::uint32_t y, std::uint32_t width) {
    // Bloque 8x8 -> cuatro baldosas 4x4 (TL, TR, BL, BR) y dentro de la baldosa
    // se guarda en filas. Es la disposicion que usa el GE (falta contrastarla
    // con una textura real; los tests solo garantizan ida y vuelta).
    const std::uint32_t block_x = x & ~7u;
    const std::uint32_t block_y = y & ~7u;
    const std::uint32_t tile = ((y & 4u) ? 32u : 0u) + ((x & 4u) ? 16u : 0u);
    const std::uint32_t inner = (y & 3u) * 4u + (x & 3u);
    return static_cast<std::size_t>(block_y) * width + block_x + tile + inner;
}

bool convert_texture(const std::uint8_t *src, std::size_t src_len,
                     std::uint32_t width, std::uint32_t height,
                     PixelFormat format, bool swizzled,
                     const std::uint32_t *clut, std::size_t clut_entries,
                     unsigned index_bits, std::vector<std::uint8_t> &out) {
    if (src == nullptr || width == 0 || height == 0) return false;
    const bool indexed = index_bits == 4 || index_bits == 8;
    if (indexed && (clut == nullptr || clut_entries == 0)) return false;
    out.assign(static_cast<std::size_t>(width) * height * 4u, 0);

    const std::size_t bpp_bits = indexed ? index_bits : (format == PixelFormat::Psm8888 ? 32u : 16u);
    const std::size_t needed = (static_cast<std::size_t>(width) * height * bpp_bits) / 8u;
    if (src_len < needed) return false;

    for (std::uint32_t y = 0; y < height; ++y) {
        for (std::uint32_t x = 0; x < width; ++x) {
            const std::size_t pixel = swizzled
                ? swizzle_offset(x, y, width)
                : static_cast<std::size_t>(y) * width + x;
            std::uint8_t rgba[4]{};
            if (indexed) {
                const std::size_t bit = pixel * index_bits;
                const std::uint8_t byte = src[bit / 8u];
                const std::uint32_t shift = index_bits == 4
                    ? static_cast<std::uint32_t>((pixel & 1u) * 4u) : 0u;
                const std::uint32_t index = index_bits == 4
                    ? (byte >> shift) & 0x0Fu : byte;
                if (index >= clut_entries) return false;
                decode16(static_cast<std::uint16_t>(clut[index]), PixelFormat::Psm4444, rgba);
            } else if (bpp_bits == 16u) {
                const std::size_t off = pixel * 2u;
                const auto value = static_cast<std::uint16_t>(
                    src[off] | (static_cast<std::uint16_t>(src[off + 1]) << 8));
                decode16(value, format, rgba);
            } else {
                const std::size_t off = pixel * 4u;
                const auto value = static_cast<std::uint32_t>(
                    src[off] | (static_cast<std::uint32_t>(src[off + 1]) << 8) |
                    (static_cast<std::uint32_t>(src[off + 2]) << 16) |
                    (static_cast<std::uint32_t>(src[off + 3]) << 24));
                decode32(value, rgba);
            }
            const std::size_t dst = (static_cast<std::size_t>(y) * width + x) * 4u;
            out[dst + 0] = rgba[0];
            out[dst + 1] = rgba[1];
            out[dst + 2] = rgba[2];
            out[dst + 3] = rgba[3];
        }
    }
    return true;
}

}  // namespace pes6::ge

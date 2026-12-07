#include "ge/ge_formats.hpp"

namespace pes6::ge {
namespace {

std::uint8_t expand5(std::uint32_t v) {
    v &= 0x1Fu;
    return static_cast<std::uint8_t>((v << 3) | (v >> 2));
}

std::uint8_t expand6(std::uint32_t v) {
    v &= 0x3Fu;
    return static_cast<std::uint8_t>((v << 2) | (v >> 4));
}

std::uint8_t expand4(std::uint32_t v) {
    v &= 0xFu;
    return static_cast<std::uint8_t>((v << 4) | v);
}

unsigned format_bits(int format) {
    switch (format) {
        case 0: case 1: case 2: case 6: return 16;
        case 3: case 7: return 32;
        case 4: return 4;
        case 5: return 8;
        default: return 0;
    }
}

std::size_t byte_offset(const TextureView &t, std::uint32_t x, std::uint32_t y,
                        unsigned bits) {
    const std::uint32_t row_bytes = t.buffer_width * bits / 8u;
    if (t.swizzled) return swizzle_offset_bytes(x * bits / 8u, y, row_bytes);
    return static_cast<std::size_t>(y) * row_bytes + (static_cast<std::size_t>(x) * bits) / 8u;
}

bool fetch16(const TextureView &t, std::size_t offset, std::uint16_t &value) {
    if (t.data == nullptr || offset + 2u > t.size) return false;
    value = static_cast<std::uint16_t>(t.data[offset] |
                                       (static_cast<std::uint16_t>(t.data[offset + 1u]) << 8u));
    return true;
}

bool fetch32(const TextureView &t, std::size_t offset, std::uint32_t &value) {
    if (t.data == nullptr || offset + 4u > t.size) return false;
    value = static_cast<std::uint32_t>(t.data[offset]) |
            (static_cast<std::uint32_t>(t.data[offset + 1u]) << 8u) |
            (static_cast<std::uint32_t>(t.data[offset + 2u]) << 16u) |
            (static_cast<std::uint32_t>(t.data[offset + 3u]) << 24u);
    return true;
}

bool clut_entry(const TextureView &t, std::uint32_t raw_index, std::uint8_t out[4]) {
    const std::uint32_t mask = t.clut_mask != 0u ? t.clut_mask : 0x1FFu;
    const std::uint32_t index = (((raw_index >> t.clut_shift) & mask) | t.clut_start) &
                                (t.clut_format == 3 ? 0xFFu : 0x1FFu);
    const unsigned entry_bytes = t.clut_format == 3 ? 4u : 2u;
    const std::size_t offset = static_cast<std::size_t>(index) * entry_bytes;
    if (t.clut == nullptr || offset + entry_bytes > t.clut_size) {
        out[0] = out[1] = out[2] = out[3] = 0;
        return false;
    }
    if (entry_bytes == 4u) {
        std::uint32_t value = 0;
        for (unsigned i = 0; i < 4u; ++i)
            value |= static_cast<std::uint32_t>(t.clut[offset + i]) << (8u * i);
        decode_ge32(value, out);
    } else {
        const std::uint16_t value = static_cast<std::uint16_t>(
            t.clut[offset] | (static_cast<std::uint16_t>(t.clut[offset + 1u]) << 8u));
        decode_ge16(value, static_cast<PixelFormat>(t.clut_format), out);
    }
    return true;
}

}  // namespace

void decode_ge16(std::uint16_t value, PixelFormat format, std::uint8_t out[4]) {
    switch (format) {
        case PixelFormat::Psm5650:
            out[0] = expand5(value);
            out[1] = expand6(value >> 5u);
            out[2] = expand5(value >> 11u);
            out[3] = 255;
            return;
        case PixelFormat::Psm5551:
            out[0] = expand5(value);
            out[1] = expand5(value >> 5u);
            out[2] = expand5(value >> 10u);
            out[3] = (value & 0x8000u) ? 255 : 0;
            return;
        case PixelFormat::Psm4444:
            out[0] = expand4(value);
            out[1] = expand4(value >> 4u);
            out[2] = expand4(value >> 8u);
            out[3] = expand4(value >> 12u);
            return;
        case PixelFormat::Psm8888:
            decode32(value, out);
            return;
    }
}

void decode_ge32(std::uint32_t value, std::uint8_t out[4]) { decode32(value, out); }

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

std::size_t swizzle_offset_bytes(std::uint32_t byte_x, std::uint32_t y,
                                 std::uint32_t row_bytes) {
    // El GE guarda la textura en bloques de 16 B x 8 filas y los deja uno tras
    // otro. Es la rotacion de 3 bits de la direccion descrita en la documentacion
    // de la PSP; equivale a esta aritmetica por bloques.
    const std::uint32_t blocks_per_row = (row_bytes + 15u) / 16u;
    const std::uint32_t block_x = byte_x / 16u;
    const std::uint32_t block_y = y / 8u;
    return static_cast<std::size_t>(block_y * blocks_per_row + block_x) * 128u +
           (y & 7u) * 16u + (byte_x & 15u);
}

std::size_t swizzle_offset(std::uint32_t x, std::uint32_t y, std::uint32_t width) {
    // Version historica para texturas de 16 bpp: devuelve el indice de pixel,
    // no el byte. Para 16 bpp un bloque de 16 B x 8 filas son 8x8 pixeles.
    const std::uint32_t blocks_per_row = (width + 7u) / 8u;
    const std::uint32_t block_x = x / 8u;
    const std::uint32_t block_y = y / 8u;
    return static_cast<std::size_t>(block_y * blocks_per_row + block_x) * 64u +
           (y & 7u) * 8u + (x & 7u);
}

std::size_t texture_bytes(std::uint32_t width, std::uint32_t height,
                          std::uint32_t buffer_width, unsigned bits_per_pixel,
                          bool swizzled) {
    if (width == 0u || height == 0u || bits_per_pixel == 0u) return 0;
    const std::uint32_t row_pixels = buffer_width != 0u ? buffer_width : width;
    const std::uint64_t row_bytes = (static_cast<std::uint64_t>(row_pixels) * bits_per_pixel + 7u) / 8u;
    if (row_bytes == 0u || row_bytes > 0x10000u) return 0;
    if (!swizzled) return static_cast<std::size_t>(row_bytes * height);
    const std::uint64_t blocks_per_row = (row_bytes + 15u) / 16u;
    const std::uint64_t block_rows = (height + 7u) / 8u;
    return static_cast<std::size_t>(blocks_per_row * block_rows * 128u);
}

bool decode_texture_rgba(const TextureView &t, std::vector<std::uint8_t> &out) {
    const unsigned bits = format_bits(t.format);
    if (t.data == nullptr || bits == 0u || t.width == 0u || t.height == 0u) return false;
    if (t.format >= 6) return false;  // T16/T32/DXT: sin soporte (se registra).
    const std::uint32_t row_pixels = t.buffer_width != 0u ? t.buffer_width : t.width;
    if (row_pixels < t.width) return false;
    out.assign(static_cast<std::size_t>(t.width) * t.height * 4u, 0);

    for (std::uint32_t y = 0; y < t.height; ++y) {
        for (std::uint32_t x = 0; x < t.width; ++x) {
            const std::size_t offset = byte_offset(t, x, y, bits);
            std::uint8_t rgba[4]{};
            if (t.format <= 3) {
                if (bits == 16u) {
                    std::uint16_t value = 0;
                    if (!fetch16(t, offset, value)) return false;
                    decode_ge16(value, static_cast<PixelFormat>(t.format), rgba);
                } else {
                    std::uint32_t value = 0;
                    if (!fetch32(t, offset, value)) return false;
                    decode_ge32(value, rgba);
                }
            } else {
                if (offset >= t.size) return false;
                const unsigned shift = (x * bits) & 7u;
                const std::uint32_t raw = (t.data[offset] >> shift) &
                                          ((1u << bits) - 1u);
                clut_entry(t, raw, rgba);
            }
            const std::size_t dst = (static_cast<std::size_t>(y) * t.width + x) * 4u;
            out[dst + 0] = rgba[0];
            out[dst + 1] = rgba[1];
            out[dst + 2] = rgba[2];
            out[dst + 3] = rgba[3];
        }
    }
    return true;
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

    const std::size_t row_bytes = (static_cast<std::size_t>(width) * bpp_bits) / 8u;
    for (std::uint32_t y = 0; y < height; ++y) {
        for (std::uint32_t x = 0; x < width; ++x) {
            const std::size_t off = swizzled
                ? swizzle_offset_bytes(static_cast<std::uint32_t>((x * bpp_bits) / 8u),
                                       y, static_cast<std::uint32_t>(row_bytes))
                : static_cast<std::size_t>(y) * row_bytes +
                      (static_cast<std::size_t>(x) * bpp_bits) / 8u;
            std::uint8_t rgba[4]{};
            if (indexed) {
                if (off >= src_len) return false;
                const std::uint32_t shift = static_cast<std::uint32_t>((x * index_bits) & 7u);
                const std::uint32_t index = (src[off] >> shift) & ((1u << index_bits) - 1u);
                if (index >= clut_entries) return false;
                decode16(static_cast<std::uint16_t>(clut[index]), PixelFormat::Psm4444, rgba);
            } else if (bpp_bits == 16u) {
                if (off + 2u > src_len) return false;
                const auto value = static_cast<std::uint16_t>(
                    src[off] | (static_cast<std::uint16_t>(src[off + 1]) << 8));
                decode16(value, format, rgba);
            } else {
                if (off + 4u > src_len) return false;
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

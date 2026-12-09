#include "ge/ge_raster.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "ge/ge_formats.hpp"
#include "ge/ge_gpu.hpp"

namespace pes6::ge {
namespace {

constexpr std::uint32_t kScreenWidth = 512;
constexpr std::uint32_t kScreenHeight = 272;
constexpr std::size_t kMaxNestedBytes = 0x10000u;   // 64 KB por sublista
constexpr std::uint32_t kMaxCommands = 1u << 20;    // tope anti-bucle
constexpr std::uint32_t kMaxJumps = 4096;
constexpr std::uint32_t kMaxTextureLog2 = 10u;      // 1024x1024 como maximo

GpuBackend *g_gpu = nullptr;
GeMemoryReader g_reader = nullptr;
void *g_reader_user = nullptr;
GeRasterStats g_stats;

struct Color8 {
    std::uint8_t r = 255, g = 255, b = 255, a = 255;
};

struct Config {
    // La paleta de depuracion solo se usa si PES6_GE_RASTER_DEBUG=1. Por
    // defecto manda el color real (vertice o textura); si no hay color valido
    // el pixel se deja como estaba.
    bool debug_colors = false;
    bool have_flat = false;
    Color8 flat{255, 255, 255, 255};

    Config() {
        if (const char *v = std::getenv("PES6_GE_RASTER_DEBUG")) {
            debug_colors = !(*v == '\0' || *v == '0');
        }
        if (const char *v = std::getenv("PES6_GE_RASTER_FLAT")) {
            const unsigned long value = std::strtoul(v, nullptr, 16);
            flat.r = static_cast<std::uint8_t>((value >> 16) & 0xFFu);
            flat.g = static_cast<std::uint8_t>((value >> 8) & 0xFFu);
            flat.b = static_cast<std::uint8_t>(value & 0xFFu);
            flat.a = 255;
            have_flat = true;
        }
    }
};

const Config &config() {
    static const Config cfg;
    return cfg;
}

constexpr Color8 kDebugPalette[8] = {
    {255, 64, 64, 255}, {64, 200, 64, 255}, {64, 96, 255, 255},
    {240, 220, 64, 255}, {64, 220, 220, 255}, {230, 64, 220, 255},
    {230, 230, 230, 255}, {128, 128, 128, 255},
};

// Layout de vertice derivado de VTYPE (mismos tamanos/alineaciones que el GE).
struct VertexLayout {
    std::uint32_t tc_type = 0;
    std::uint32_t color_type = 0;
    std::uint32_t position_type = 0;
    std::uint32_t index_type = 0;
    std::uint32_t tc_offset = 0;
    std::uint32_t color_offset = 0;
    std::uint32_t position_offset = 0;
    std::uint32_t stride = 0;
    bool through = false;
};

std::uint32_t align_up(std::uint32_t value, std::uint32_t alignment) {
    return alignment <= 1u ? value : (value + alignment - 1u) & ~(alignment - 1u);
}

bool build_layout(std::uint32_t type, VertexLayout &layout) {
    static constexpr std::uint32_t kTcSize[4] = {0u, 2u, 4u, 8u};
    static constexpr std::uint32_t kTcAlign[4] = {1u, 1u, 2u, 4u};
    static constexpr std::uint32_t kColorSize[8] = {0u, 0u, 0u, 0u, 2u, 2u, 2u, 4u};
    static constexpr std::uint32_t kColorAlign[8] = {1u, 1u, 1u, 1u, 2u, 2u, 2u, 4u};
    static constexpr std::uint32_t kNormalSize[4] = {0u, 3u, 6u, 12u};
    static constexpr std::uint32_t kNormalAlign[4] = {1u, 1u, 2u, 4u};
    static constexpr std::uint32_t kPositionSize[4] = {0u, 3u, 6u, 12u};
    static constexpr std::uint32_t kPositionAlign[4] = {1u, 1u, 2u, 4u};
    static constexpr std::uint32_t kWeightSize[4] = {0u, 1u, 2u, 4u};
    static constexpr std::uint32_t kWeightAlign[4] = {1u, 1u, 2u, 4u};

    layout = VertexLayout{};
    layout.tc_type = type & 3u;
    layout.color_type = (type >> 2u) & 7u;
    const std::uint32_t normal_type = (type >> 5u) & 3u;
    layout.position_type = (type >> 7u) & 3u;
    layout.index_type = (type >> 11u) & 3u;
    const std::uint32_t weight_type = (type >> 9u) & 3u;
    const std::uint32_t weight_count = ((type >> 14u) & 7u) + 1u;
    const std::uint32_t morph_count = ((type >> 18u) & 7u) + 1u;
    layout.through = (type & (1u << 23u)) != 0u;
    if (layout.position_type == 0u) return false;

    std::uint32_t offset = 0;
    if (weight_type != 0u) {
        offset = align_up(offset, kWeightAlign[weight_type]);
        offset += kWeightSize[weight_type] * weight_count;
    }
    offset = align_up(offset, kTcAlign[layout.tc_type]);
    layout.tc_offset = offset;
    offset += kTcSize[layout.tc_type];
    offset = align_up(offset, kColorAlign[layout.color_type]);
    layout.color_offset = offset;
    offset += kColorSize[layout.color_type];
    offset = align_up(offset, kNormalAlign[normal_type]);
    offset += kNormalSize[normal_type];
    offset = align_up(offset, kPositionAlign[layout.position_type]);
    layout.position_offset = offset;
    offset += kPositionSize[layout.position_type];

    const std::uint32_t final_align = std::max({kTcAlign[layout.tc_type],
                                                kColorAlign[layout.color_type],
                                                kNormalAlign[normal_type],
                                                kPositionAlign[layout.position_type],
                                                kWeightAlign[weight_type]});
    const std::uint32_t one_size = align_up(offset, final_align);
    layout.stride = one_size * morph_count;
    return layout.stride != 0u;
}

std::uint32_t le16(const std::uint8_t *p) {
    return static_cast<std::uint32_t>(p[0]) |
           (static_cast<std::uint32_t>(p[1]) << 8);
}

std::uint32_t le32(const std::uint8_t *p) {
    return static_cast<std::uint32_t>(p[0]) |
           (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) |
           (static_cast<std::uint32_t>(p[3]) << 24);
}

float float24(std::uint32_t value) {
    const std::uint32_t bits = value << 8u;
    float result = 0.0f;
    std::memcpy(&result, &bits, sizeof result);
    return result;
}

const std::uint8_t *read_exact(std::uint32_t address, std::size_t length) {
    if (g_reader == nullptr || length == 0u) return nullptr;
    return g_reader(g_reader_user, address, length);
}

// Intenta resolver una direccion fisica de 28 bits en las regiones del guest.
// La direccion de textura ya lleva el bit de region (0x04 EDRAM / 0x08 RAM) en
// los 4 bits altos de TBW, asi que se prueba tal cual antes de completarla.
const std::uint8_t *resolve_region(std::uint32_t address, std::size_t length,
                                   std::uint32_t *canonical = nullptr) {
    const std::uint32_t candidates[] = {
        address,
        (address & 0x0FFFFFFFu) | 0x08000000u,
        (address & 0x001FFFFFu) | 0x04000000u,
        address & 0x1FFFFFFFu,
    };
    for (std::uint32_t candidate : candidates) {
        if (const std::uint8_t *p = read_exact(candidate, length)) {
            if (canonical != nullptr) *canonical = candidate;
            return p;
        }
    }
    return nullptr;
}

// Los registros de direccion del GE solo guardan 24/28 bits. Los datos de PES 6
// viven en RAM (0x08......) o, para algunas listas, en EDRAM (0x04......); se
// elige la region donde la palabra es legible. Si ninguna responde se asume RAM.
// Registro BASE (0x10) vigente: el GE forma las direcciones con los bits 16-19
// de BASE como bits 24-27 (0x04 = EDRAM, 0x08 = RAM) mas el offset de 24 bits.
std::uint32_t g_base_reg = 0u;

std::uint32_t guest_address_for(std::uint32_t imm) {
    if ((g_base_reg & 0x000F0000u) != 0u) {
        const std::uint32_t exact = ((g_base_reg & 0x000F0000u) << 8u) | (imm & 0x00FFFFFFu);
        if (read_exact(exact, 4u) != nullptr) return exact;
    }
    const std::uint32_t ram = 0x08000000u | imm;
    if (read_exact(ram, 4u) != nullptr) return ram;
    const std::uint32_t edram = 0x04000000u | imm;
    if (read_exact(edram, 4u) != nullptr) return edram;
    const std::uint32_t canonical = imm & 0x1FFFFFFFu;
    if (read_exact(canonical, 4u) != nullptr) return canonical;
    return ram;
}

// Resuelve una direccion de salto/sublista. Si cae dentro del buffer de la
// lista original, recorta la longitud a lo que queda de ese buffer.
bool resolve_segment(std::uint32_t address, const std::uint8_t *list,
                     std::size_t list_len, const std::uint8_t *&data,
                     std::size_t &length) {
    data = nullptr;
    length = 0;
    for (std::size_t want = kMaxNestedBytes; want >= 4u; want >>= 1) {
        if (const std::uint8_t *p = read_exact(address, want)) {
            data = p;
            length = want;
            if (list != nullptr && p >= list && p < list + list_len) {
                length = static_cast<std::size_t>(list + list_len - p);
            }
            return true;
        }
    }
    return false;
}

// ---------------------------------------------------------------------------
// Estado de textura (TPSM/TBP/TBW/TSIZE/CLUT). Nombres de registro del GE:
//   0xA0-0xA7 TBP0-7, 0xA8-0xAF TBW0-7, 0xB8-0xBF TSIZE0-7,
//   0xC2 TMODE (bit 0 = swizzle), 0xC3 TPSM, 0xC5 CMODE,
//   0xB0/0xB1 CBP/CBPH (puntero de la paleta).
// ---------------------------------------------------------------------------

struct TextureState {
    bool valid = false;
    bool unsupported = false;
    std::uint32_t address = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t buffer_width = 0;
    int format = 0;
    bool swizzled = false;
    std::uint32_t clut_address = 0;
    int clut_format = 0;
    unsigned clut_shift = 0;
    unsigned clut_mask = 0;
    unsigned clut_start = 0;
};

unsigned format_bits(int format) {
    switch (format) {
        case 0: case 1: case 2: case 6: return 16;
        case 3: case 7: return 32;
        case 4: return 4;
        case 5: return 8;
        default: return 0;
    }
}

bool same_texture(const TextureState &a, const TextureState &b) {
    return a.valid == b.valid && a.unsupported == b.unsupported &&
           a.address == b.address && a.width == b.width && a.height == b.height &&
           a.buffer_width == b.buffer_width && a.format == b.format &&
           a.swizzled == b.swizzled && a.clut_address == b.clut_address &&
           a.clut_format == b.clut_format && a.clut_shift == b.clut_shift &&
           a.clut_mask == b.clut_mask && a.clut_start == b.clut_start;
}

TextureState texture_state(const std::uint32_t *regs) {
    TextureState t;
    t.address = (regs[0xA0] & 0x00FFFFF0u) |
                ((regs[0xA8] << 8u) & 0x0F000000u);
    const std::uint32_t size = regs[0xB8];
    const std::uint32_t width_log = size & 0xFu;
    const std::uint32_t height_log = (size >> 8u) & 0xFu;
    t.width = 1u << width_log;
    t.height = 1u << height_log;
    t.buffer_width = regs[0xA8] & 0xFFFFu;
    if (t.buffer_width == 0u) t.buffer_width = t.width;
    if (t.buffer_width < t.width) t.buffer_width = t.width;
    t.format = static_cast<int>(regs[0xC3] & 0xFu);
    t.swizzled = (regs[0xC2] & 1u) != 0u;
    t.unsupported = t.format >= 6 || format_bits(t.format) == 0u;
    const bool configured = size != 0u || regs[0xA0] != 0u;
    if (std::getenv("PES6_GE_TEX_TRACE") != nullptr) {
        std::fprintf(stderr, "[tex] addr=%08X %ux%u bw=%u fmt=%d sw=%d clut=%08X cmode=%08X\n",
                     t.address, t.width, t.height, t.buffer_width, t.format,
                     t.swizzled ? 1 : 0, (regs[0xB0] & 0x00FFFFF0u) | ((regs[0xB1] << 8u) & 0x0F000000u), regs[0xC5]);
    }
    t.valid = configured && !t.unsupported && width_log <= kMaxTextureLog2 &&
              height_log <= kMaxTextureLog2 && format_bits(t.format) != 0u;
    t.clut_address = (regs[0xB0] & 0x00FFFFF0u) |
                     ((regs[0xB1] << 8u) & 0x0F000000u);
    const std::uint32_t cmode = regs[0xC5];
    t.clut_format = static_cast<int>(cmode & 3u);
    t.clut_shift = (cmode >> 2u) & 0x1Fu;
    t.clut_mask = (cmode >> 8u) & 0xFFu;
    t.clut_start = ((cmode >> 16u) & 0x1Fu) << 4u;
    return t;
}

struct TextureCache {
    TextureState state;
    bool attempted = false;
    bool ok = false;
    std::vector<std::uint8_t> rgba;
};

bool prepare_texture(const TextureState &state, TextureCache &cache) {
    if (cache.attempted && same_texture(cache.state, state)) return cache.ok;
    cache = TextureCache{};
    cache.state = state;
    cache.attempted = true;
    if (!state.valid) return false;

    const unsigned bits = format_bits(state.format);
    const std::size_t bytes = texture_bytes(state.width, state.height,
                                            state.buffer_width, bits,
                                            state.swizzled);
    if (bytes == 0u) return false;
    std::uint32_t canonical = 0;
    const std::uint8_t *pixels = resolve_region(state.address, bytes, &canonical);
    if (pixels == nullptr) return false;

    TextureView view;
    view.data = pixels;
    view.size = bytes;
    view.width = state.width;
    view.height = state.height;
    view.buffer_width = state.buffer_width;
    view.format = state.format;
    view.swizzled = state.swizzled;
    if (state.format >= 4) {
        const unsigned entry_bytes = state.clut_format == 3 ? 4u : 2u;
        const std::size_t entries = state.clut_format == 3 ? 256u : 512u;
        const std::size_t clut_bytes = entries * entry_bytes;
        const std::uint8_t *clut = resolve_region(state.clut_address, clut_bytes);
        if (clut == nullptr) return false;  // sin paleta no hay color valido
        view.clut = clut;
        view.clut_size = clut_bytes;
        view.clut_format = state.clut_format;
        view.clut_shift = state.clut_shift;
        view.clut_mask = state.clut_mask;
        view.clut_start = state.clut_start;
    }
    cache.ok = decode_texture_rgba(view, cache.rgba);
    if (std::getenv("PES6_GE_TEX_TRACE") != nullptr && state.format == 4) {
        static int n = 0;
        if (n++ >= 0) {
            std::size_t nz = 0, opaque = 0, rawnz = 0;
            for (std::size_t i = 0; i < view.size; ++i) if (view.data[i]) ++rawnz;
            std::fprintf(stderr, "[tex] raw bytes=%zu nonzero=%zu\n", view.size, rawnz);
            for (std::size_t i = 0; i + 3 < cache.rgba.size(); i += 4) {
                if (cache.rgba[i] | cache.rgba[i + 1] | cache.rgba[i + 2]) ++nz;
                if (cache.rgba[i + 3]) ++opaque;
            }
            std::fprintf(stderr, "[tex] decode ok=%d nonzero_rgb=%zu alpha>0=%zu clut0..3=%08X %08X %08X %08X\n",
                         cache.ok ? 1 : 0, nz, opaque,
                         view.clut ? *reinterpret_cast<const std::uint32_t *>(view.clut) : 0u,
                         view.clut ? *reinterpret_cast<const std::uint32_t *>(view.clut + 4) : 0u,
                         view.clut ? *reinterpret_cast<const std::uint32_t *>(view.clut + 8) : 0u,
                         view.clut ? *reinterpret_cast<const std::uint32_t *>(view.clut + 12) : 0u);
            if (FILE *f = std::fopen("/tmp/glyph.ppm", "wb")) {
                std::fprintf(f, "P6\n128 128\n255\n");
                for (std::size_t i = 0; i + 3 < cache.rgba.size(); i += 4) {
                    unsigned char a = cache.rgba[i + 3];
                    unsigned char px[3] = {a, a, a};
                    std::fwrite(px, 1, 3, f);
                }
                std::fclose(f);
            }
        }
    }
    return cache.ok;
}

std::uint8_t clamp_channel(float value);

struct Sampler {
    const std::vector<std::uint8_t> *rgba = nullptr;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint8_t wrap_u = 1;
    std::uint8_t wrap_v = 1;
    bool linear = false;  // TFILTER (0xC6): min/mag lineal

    bool fetch(int x, int y, float out[4]) const {
        const unsigned cx = wrap_coord(x, width, wrap_u);
        const unsigned cy = wrap_coord(y, height, wrap_v);
        const std::size_t offset = (static_cast<std::size_t>(cy) * width + cx) * 4u;
        if (offset + 4u > rgba->size()) return false;
        for (int i = 0; i < 4; ++i) out[i] = (*rgba)[offset + i];
        return true;
    }

    bool sample(float u, float v, Color8 &out) const {
        if (rgba == nullptr || rgba->empty() || width == 0u || height == 0u)
            return false;
        if (linear) {
            const float fu = u - 0.5f, fv = v - 0.5f;
            const int x0 = static_cast<int>(std::floor(fu));
            const int y0 = static_cast<int>(std::floor(fv));
            const float tx = fu - static_cast<float>(x0), ty = fv - static_cast<float>(y0);
            float p[4][4];
            if (fetch(x0, y0, p[0]) && fetch(x0 + 1, y0, p[1]) &&
                fetch(x0, y0 + 1, p[2]) && fetch(x0 + 1, y0 + 1, p[3])) {
                float r[4];
                for (int i = 0; i < 4; ++i) {
                    const float top = p[0][i] + (p[1][i] - p[0][i]) * tx;
                    const float bot = p[2][i] + (p[3][i] - p[2][i]) * tx;
                    r[i] = top + (bot - top) * ty;
                }
                out.r = clamp_channel(r[0]); out.g = clamp_channel(r[1]);
                out.b = clamp_channel(r[2]); out.a = clamp_channel(r[3] + 0.5f);
                return true;
            }
        }
        const int x = static_cast<int>(std::floor(u));
        const int y = static_cast<int>(std::floor(v));
        const unsigned cx = wrap_coord(x, width, wrap_u);
        const unsigned cy = wrap_coord(y, height, wrap_v);
        const std::size_t offset = (static_cast<std::size_t>(cy) * width + cx) * 4u;
        if (offset + 4u > rgba->size()) return false;
        out.r = (*rgba)[offset + 0];
        out.g = (*rgba)[offset + 1];
        out.b = (*rgba)[offset + 2];
        out.a = (*rgba)[offset + 3];
        return true;
    }
};

// Valor de pixel para el framebuffer del guest (orden real de la PSP: BGR).
std::uint32_t encode_color(const Color8 &c, std::uint32_t format) {
    const std::uint32_t r5 = c.r >> 3, g5 = c.g >> 3, b5 = c.b >> 3;
    const std::uint32_t r4 = c.r >> 4, g4 = c.g >> 4, b4 = c.b >> 4, a4 = c.a >> 4;
    switch (format) {
        case 0u:  // 565: BBBBBGGGGGGRRRRR
            return r5 | ((c.g >> 2) << 5) | (b5 << 11);
        case 1u:  // 5551: ABBBBBGGGGGRRRRR
            return r5 | (g5 << 5) | (b5 << 10) | (c.a >= 128 ? 0x8000u : 0u);
        case 2u:  // 4444: AAAABBBBGGGGRRRR
            return r4 | (g4 << 4) | (b4 << 8) | (a4 << 12);
        default:  // 8888 (bytes RGBA)
            return static_cast<std::uint32_t>(c.r) |
                   (static_cast<std::uint32_t>(c.g) << 8) |
                   (static_cast<std::uint32_t>(c.b) << 16) |
                   (static_cast<std::uint32_t>(c.a) << 24);
    }
}

struct Target {
    std::uint8_t *data = nullptr;
    std::size_t size = 0;
    std::uint32_t base = 0;
    std::uint32_t stride = 0;
    std::uint32_t bpp = 2;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t format = 1;
};

bool write_pixel(Target &t, int x, int y, std::uint32_t value) {
    if (x < 0 || y < 0 || static_cast<std::uint32_t>(x) >= t.width ||
        static_cast<std::uint32_t>(y) >= t.height) {
        return false;
    }
    const std::size_t offset = static_cast<std::size_t>(t.base) +
        static_cast<std::size_t>(y) * t.stride * t.bpp +
        static_cast<std::size_t>(x) * t.bpp;
    if (offset + t.bpp > t.size) return false;
    t.data[offset] = static_cast<std::uint8_t>(value & 0xFFu);
    t.data[offset + 1] = static_cast<std::uint8_t>((value >> 8) & 0xFFu);
    if (t.bpp == 4u) {
        t.data[offset + 2] = static_cast<std::uint8_t>((value >> 16) & 0xFFu);
        t.data[offset + 3] = static_cast<std::uint8_t>((value >> 24) & 0xFFu);
    }
    return true;
}

float edge(float ax, float ay, float bx, float by, float px, float py) {
    return (px - ax) * (by - ay) - (py - ay) * (bx - ax);
}

struct RVertex {
    float x = 0.0f;
    float y = 0.0f;
    float u = 0.0f;  // en texels
    float v = 0.0f;
    Color8 color{255, 255, 255, 255};
    bool valid = false;
    bool has_uv = false;
    bool has_color = false;
};

struct DrawContext {
    const Config *cfg = nullptr;
    Target *target = nullptr;
    bool use_texture = false;
    Sampler sampler;
    bool debug = false;
    std::uint64_t triangle_index = 0;
    // Vertices sin color: el GE usa el color ambiental del material (0x55/0x58).
    bool use_ambient = false;
    Color8 ambient{255, 255, 255, 255};
    bool tex_replace = false;   // TFUNC = REPLACE (3)
    bool blend = false;         // ALPHA_BLEND_ENABLE (0x21)
    int cur_x = -1, cur_y = -1;
    // Backend GPU: los triangulos no se rasterizan en CPU.
    GpuBackend *gpu = nullptr;
    GpuDrawState gstate;
    std::uint32_t gtex_w = 1, gtex_h = 1;
};

// Lee un pixel del framebuffer destino como RGBA8 (para el blending).
bool read_target_color(const Target &t, int x, int y, Color8 &out) {
    if (x < 0 || y < 0 || static_cast<std::uint32_t>(x) >= t.width ||
        static_cast<std::uint32_t>(y) >= t.height) return false;
    const std::size_t offset = static_cast<std::size_t>(t.base) +
        static_cast<std::size_t>(y) * t.stride * t.bpp + static_cast<std::size_t>(x) * t.bpp;
    if (offset + t.bpp > t.size) return false;
    std::uint32_t v = t.data[offset] | (static_cast<std::uint32_t>(t.data[offset + 1]) << 8);
    if (t.bpp == 4u)
        v |= (static_cast<std::uint32_t>(t.data[offset + 2]) << 16) |
             (static_cast<std::uint32_t>(t.data[offset + 3]) << 24);
    auto e5 = [](std::uint32_t c) { return static_cast<std::uint8_t>((c << 3) | (c >> 2)); };
    auto e4 = [](std::uint32_t c) { return static_cast<std::uint8_t>((c << 4) | c); };
    switch (t.format) {
        case 0u:
            out = Color8{e5(v & 31u), static_cast<std::uint8_t>(((v >> 5) & 63u) << 2 | ((v >> 5) & 63u) >> 4), e5((v >> 11) & 31u), 255};
            break;
        case 1u:
            out = Color8{e5(v & 31u), e5((v >> 5) & 31u), e5((v >> 10) & 31u), 255};
            break;
        case 2u:
            out = Color8{e4(v & 15u), e4((v >> 4) & 15u), e4((v >> 8) & 15u), 255};
            break;
        default:
            out = Color8{static_cast<std::uint8_t>(v & 255u), static_cast<std::uint8_t>((v >> 8) & 255u),
                         static_cast<std::uint8_t>((v >> 16) & 255u), 255};
    }
    return true;
}

std::uint8_t clamp_channel(float value) {
    return static_cast<std::uint8_t>(std::clamp(value, 0.0f, 255.0f));
}

Color8 lerp_color(const Color8 &a, const Color8 &b, const Color8 &c,
                  float wa, float wb, float wc) {
    Color8 out;
    out.r = clamp_channel(a.r * wa + b.r * wb + c.r * wc);
    out.g = clamp_channel(a.g * wa + b.g * wb + c.g * wc);
    out.b = clamp_channel(a.b * wa + b.b * wb + c.b * wc);
    out.a = clamp_channel(a.a * wa + b.a * wb + c.a * wc);
    return out;
}

Color8 modulate(const Color8 &v, const Color8 &t) {
    Color8 out;
    out.r = static_cast<std::uint8_t>((v.r * t.r + 127u) / 255u);
    out.g = static_cast<std::uint8_t>((v.g * t.g + 127u) / 255u);
    out.b = static_cast<std::uint8_t>((v.b * t.b + 127u) / 255u);
    out.a = static_cast<std::uint8_t>((v.a * t.a + 127u) / 255u);
    return out;
}

std::uint32_t debug_pixel(DrawContext &ctx) {
    const Color8 &c = kDebugPalette[ctx.triangle_index & 7u];
    return encode_color(c, ctx.target->format);
}

bool resolve_fragment(DrawContext &ctx, const RVertex &a, const RVertex &b,
                      const RVertex &c, float wa, float wb, float wc,
                      std::uint32_t &pixel) {
    if (ctx.debug) {
        // Modo de depuracion: paleta por triangulo, como en el paso 2.
        pixel = debug_pixel(ctx);
        g_stats.used_debug_color = true;
        return true;
    }
    bool have_vertex_color = a.has_color || b.has_color || c.has_color;
    bool visible = false;
    Color8 color;
    if (!have_vertex_color && ctx.use_ambient) {
        color = ctx.ambient;
        have_vertex_color = true;
        visible = color.a != 0u;
    } else if (have_vertex_color) {
        color = lerp_color(a.has_color ? a.color : Color8{255, 255, 255, 255},
                           b.has_color ? b.color : Color8{255, 255, 255, 255},
                           c.has_color ? c.color : Color8{255, 255, 255, 255},
                           wa, wb, wc);
        visible = color.a != 0u;
    }

    if (ctx.use_texture && (a.has_uv || b.has_uv || c.has_uv)) {
        const float u = a.u * wa + b.u * wb + c.u * wc;
        const float v = a.v * wa + b.v * wb + c.v * wc;
        Color8 texel;
        if (ctx.sampler.sample(u, v, texel)) {
            g_stats.sampled_texels++;
            if (texel.a == 0u) return false;  // alfa 0 = transparente
            color = (have_vertex_color && !ctx.tex_replace) ? modulate(color, texel) : texel;
            visible = color.a != 0u;
        }
    }
    if (visible && ctx.blend && color.a < 255u) {
        Color8 dst;
        if (read_target_color(*ctx.target, ctx.cur_x, ctx.cur_y, dst)) {
            const unsigned sa = color.a;
            color.r = static_cast<std::uint8_t>((color.r * sa + dst.r * (255u - sa) + 127u) / 255u);
            color.g = static_cast<std::uint8_t>((color.g * sa + dst.g * (255u - sa) + 127u) / 255u);
            color.b = static_cast<std::uint8_t>((color.b * sa + dst.b * (255u - sa) + 127u) / 255u);
            color.a = 255u;
        }
    }

    if (visible) {
        pixel = encode_color(color, ctx.target->format);
        return true;
    }
    // Sin color valido: no se inventa nada y el pixel se deja como estaba.
    return false;
}


// ---- Ruta GPU ---------------------------------------------------------------
std::uint32_t pack_rgba(const Color8 &c) {
    return static_cast<std::uint32_t>(c.r) | (static_cast<std::uint32_t>(c.g) << 8u) |
           (static_cast<std::uint32_t>(c.b) << 16u) | (static_cast<std::uint32_t>(c.a) << 24u);
}

std::uint64_t hash_bytes(const std::uint8_t *p, std::size_t n, std::uint64_t h) {
    std::size_t i = 0;
    for (; i + 8u <= n; i += 8u) {
        std::uint64_t w;
        std::memcpy(&w, p + i, 8u);
        h = (h ^ w) * 0x9E3779B97F4A7C15ull;
        h ^= h >> 32u;
    }
    for (; i < n; ++i) h = (h ^ p[i]) * 0x100000001B3ull;
    return h ^ (h >> 29u);
}

struct GpuTexCache {
    TextureState state;
    bool attempted = false;
    std::uint32_t handle = 0;
    // Memoria de las ultimas texturas de ESTA ejecucion de lista. La lista se
    // ejecuta de forma sincrona en el hilo del juego, asi que la memoria de
    // la CPU (pixeles y paleta) no cambia entre sus primitivas: identificar
    // otra vez una textura ya vista no necesita volver a hashear sus bytes.
    // Las texturas en VRAM se excluyen (el propio GE puede reescribirlas).
    struct Memo {
        TextureState state;
        std::uint32_t handle = 0;
    };
    Memo memo[16];
    unsigned memo_count = 0;
    unsigned memo_next = 0;
};

// Sube (o reutiliza) la textura del estado actual; la clave es el contenido.
std::uint32_t gpu_texture_handle(const TextureState &state, GpuTexCache &cache) {
    if (cache.attempted && same_texture(cache.state, state)) return cache.handle;
    for (unsigned i = 0; i < cache.memo_count; ++i) {
        if (same_texture(cache.memo[i].state, state)) {
            cache.state = state;
            cache.attempted = true;
            cache.handle = cache.memo[i].handle;
            return cache.handle;
        }
    }
    cache.state = state;
    cache.attempted = true;
    cache.handle = 0;
    if (!state.valid || g_gpu == nullptr) return 0;
    const unsigned bits = format_bits(state.format);
    const std::size_t bytes = texture_bytes(state.width, state.height, state.buffer_width,
                                            bits, state.swizzled);
    if (bytes == 0u) return 0;
    const std::uint8_t *pixels = resolve_region(state.address, bytes);
    if (pixels == nullptr) return 0;
    std::uint64_t key = hash_bytes(pixels, bytes, 0xCBF29CE484222325ull);
    key ^= (static_cast<std::uint64_t>(state.width) << 1u) ^
           (static_cast<std::uint64_t>(state.height) << 12u) ^
           (static_cast<std::uint64_t>(state.buffer_width) << 24u) ^
           (static_cast<std::uint64_t>(state.format) << 40u) ^
           (state.swizzled ? 0x5555000000000000ull : 0ull);
    if (state.format >= 4) {
        const unsigned entry_bytes = state.clut_format == 3 ? 4u : 2u;
        const std::size_t entries = state.clut_format == 3 ? 256u : 512u;
        const std::uint8_t *clut = resolve_region(state.clut_address, entries * entry_bytes);
        if (clut == nullptr) return 0;
        key = hash_bytes(clut, entries * entry_bytes, key);
        key ^= (static_cast<std::uint64_t>(state.clut_format) << 3u) ^
               (static_cast<std::uint64_t>(state.clut_shift) << 8u) ^
               (static_cast<std::uint64_t>(state.clut_mask) << 16u) ^
               (static_cast<std::uint64_t>(state.clut_start) << 28u);
    }
    if (key == 0u) key = 1u;
    std::uint32_t handle = g_gpu->find_texture(key);
    if (handle == 0u) {
        TextureCache tmp;
        if (!prepare_texture(state, tmp) || tmp.rgba.size() < static_cast<std::size_t>(state.width) * state.height * 4u)
            return 0;
        handle = g_gpu->create_texture(key, state.width, state.height, tmp.rgba.data());
    }
    cache.handle = handle;
    if (handle != 0u && (state.address & 0x3F800000u) != 0x04000000u) {
        const unsigned slot = cache.memo_count < 16u ? cache.memo_count++ : (cache.memo_next++ & 15u);
        cache.memo[slot].state = state;
        cache.memo[slot].handle = handle;
    }
    if (std::getenv("PES6_GPU_TEX") != nullptr) {
        static int n = 0;
        if (n++ < 8) {
            std::fprintf(stderr,
                         "[gpu-tex] addr=%08X %ux%u fmt=%u sw=%d key=%016llX handle=%u\n",
                         state.address, state.width, state.height, state.format,
                         state.swizzled ? 1 : 0,
                         static_cast<unsigned long long>(key), handle);
        }
    }
    return handle;
}

GpuVertex gpu_vertex(const DrawContext &ctx, const RVertex &v, std::uint32_t color) {
    GpuVertex out;
    out.x = v.x;
    out.y = v.y;
    out.rgba = color;
    if (v.has_uv && ctx.gtex_w != 0u && ctx.gtex_h != 0u) {
        out.u = v.u / static_cast<float>(ctx.gtex_w);
        out.v = v.v / static_cast<float>(ctx.gtex_h);
    }
    return out;
}

void gpu_triangle(DrawContext &ctx, const RVertex &a, const RVertex &b, const RVertex &c) {
    const bool have_color = a.has_color || b.has_color || c.has_color;
    std::uint32_t ca = 0xFFFFFFFFu, cb = 0xFFFFFFFFu, cc = 0xFFFFFFFFu;
    if (have_color) {
        if (a.has_color) ca = pack_rgba(a.color);
        if (b.has_color) cb = pack_rgba(b.color);
        if (c.has_color) cc = pack_rgba(c.color);
    } else if (ctx.use_ambient) {
        ca = cb = cc = pack_rgba(ctx.ambient);
    }
    GpuDrawState st = ctx.gstate;
    if (!(a.has_uv || b.has_uv || c.has_uv)) st.texture = 0;
    const GpuVertex tri[3] = {gpu_vertex(ctx, a, ca), gpu_vertex(ctx, b, cb),
                              gpu_vertex(ctx, c, cc)};
    ctx.gpu->draw_triangles(st, tri, 3u);
    ++g_stats.triangles;
}

void gpu_line(DrawContext &ctx, const RVertex &a, const RVertex &b) {
    // Linea de 1 pixel como un quad fino.
    float dx = b.x - a.x, dy = b.y - a.y;
    const float len = std::sqrt(dx * dx + dy * dy);
    if (len < 1.0e-6f) dx = 1.0f, dy = 0.0f;
    else dx /= len, dy /= len;
    const float nx = -dy * 0.5f, ny = dx * 0.5f;
    RVertex p0 = a, p1 = a, p2 = b, p3 = b;
    p0.x += nx; p0.y += ny; p1.x -= nx; p1.y -= ny;
    p2.x += nx; p2.y += ny; p3.x -= nx; p3.y -= ny;
    gpu_triangle(ctx, p0, p1, p2);
    gpu_triangle(ctx, p1, p3, p2);
}

void gpu_point(DrawContext &ctx, const RVertex &v) {
    RVertex p0 = v, p1 = v, p2 = v, p3 = v;
    p1.x += 1.0f; p2.y += 1.0f; p3.x += 1.0f; p3.y += 1.0f;
    gpu_triangle(ctx, p0, p1, p2);
    gpu_triangle(ctx, p1, p3, p2);
}

void raster_triangle(DrawContext &ctx, const RVertex &a, const RVertex &b,
                     const RVertex &c) {
    if (ctx.gpu != nullptr) {
        gpu_triangle(ctx, a, b, c);
        return;
    }
    Target &target = *ctx.target;
    const float area = (b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y);
    if (!std::isfinite(area) || std::fabs(area) < 1.0e-6f) {
        ++g_stats.clipped_triangles;
        return;
    }
    const float min_x = std::min({a.x, b.x, c.x});
    const float max_x = std::max({a.x, b.x, c.x});
    const float min_y = std::min({a.y, b.y, c.y});
    const float max_y = std::max({a.y, b.y, c.y});
    if (!std::isfinite(min_x) || !std::isfinite(max_x) ||
        !std::isfinite(min_y) || !std::isfinite(max_y)) {
        ++g_stats.clipped_triangles;
        return;
    }
    if (max_x < 0.0f || max_y < 0.0f ||
        min_x > static_cast<float>(target.width) ||
        min_y > static_cast<float>(target.height)) {
        ++g_stats.clipped_triangles;
        return;
    }
    const int start_x = std::max(0, static_cast<int>(std::floor(min_x)));
    const int end_x = std::min(static_cast<int>(target.width) - 1,
                               static_cast<int>(std::ceil(max_x)));
    const int start_y = std::max(0, static_cast<int>(std::floor(min_y)));
    const int end_y = std::min(static_cast<int>(target.height) - 1,
                               static_cast<int>(std::ceil(max_y)));
    const bool positive = area > 0.0f;
    std::uint64_t written = 0;
    std::uint64_t transparent = 0;
    for (int y = start_y; y <= end_y; ++y) {
        const float py = static_cast<float>(y) + 0.5f;
        for (int x = start_x; x <= end_x; ++x) {
            const float px = static_cast<float>(x) + 0.5f;
            const float w0 = edge(b.x, b.y, c.x, c.y, px, py);
            const float w1 = edge(c.x, c.y, a.x, a.y, px, py);
            const float w2 = edge(a.x, a.y, b.x, b.y, px, py);
            const bool inside = positive ? (w0 <= 0.0f && w1 <= 0.0f && w2 <= 0.0f)
                                         : (w0 >= 0.0f && w1 >= 0.0f && w2 >= 0.0f);
            if (!inside) continue;
            const float wsum = w0 + w1 + w2;
            if (!std::isfinite(wsum) || std::fabs(wsum) < 1.0e-6f) continue;
            std::uint32_t pixel = 0;
            ctx.cur_x = x; ctx.cur_y = y;
            if (!resolve_fragment(ctx, a, b, c, w0 / wsum, w1 / wsum, w2 / wsum,
                                  pixel)) {
                ++transparent;
                continue;
            }
            if (write_pixel(target, x, y, pixel)) ++written;
        }
    }
    ++g_stats.triangles;
    g_stats.pixels += written;
    g_stats.transparent_pixels += transparent;
    if (ctx.debug) ++ctx.triangle_index;
}

void raster_line(DrawContext &ctx, const RVertex &a, const RVertex &b) {
    if (ctx.gpu != nullptr) {
        gpu_line(ctx, a, b);
        return;
    }
    const float dx = b.x - a.x;
    const float dy = b.y - a.y;
    const int steps = static_cast<int>(std::ceil(std::max(std::fabs(dx),
                                                          std::fabs(dy))));
    if (steps <= 0) {
        std::uint32_t pixel = 0;
        if (resolve_fragment(ctx, a, b, b, 1.0f, 0.0f, 0.0f, pixel))
            write_pixel(*ctx.target, static_cast<int>(a.x), static_cast<int>(a.y),
                        pixel);
        return;
    }
    for (int i = 0; i <= steps; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(steps);
        const int x = static_cast<int>(std::floor(a.x + (b.x - a.x) * t + 0.5f));
        const int y = static_cast<int>(std::floor(a.y + (b.y - a.y) * t + 0.5f));
        RVertex p;
        p.x = static_cast<float>(x);
        p.y = static_cast<float>(y);
        p.u = a.u + (b.u - a.u) * t;
        p.v = a.v + (b.v - a.v) * t;
        p.has_uv = a.has_uv || b.has_uv;
        p.has_color = a.has_color || b.has_color;
        p.color = lerp_color(a.color, b.color, b.color, 1.0f - t, t, 0.0f);
        std::uint32_t pixel = 0;
        if (resolve_fragment(ctx, p, p, p, 1.0f, 0.0f, 0.0f, pixel))
            write_pixel(*ctx.target, x, y, pixel);
    }
    ++g_stats.triangles;
    if (ctx.debug) ++ctx.triangle_index;
}

void raster_point(DrawContext &ctx, const RVertex &v) {
    if (ctx.gpu != nullptr) {
        gpu_point(ctx, v);
        return;
    }
    std::uint32_t pixel = 0;
    if (resolve_fragment(ctx, v, v, v, 1.0f, 0.0f, 0.0f, pixel))
        write_pixel(*ctx.target, static_cast<int>(std::floor(v.x)),
                    static_cast<int>(std::floor(v.y)), pixel);
    if (ctx.debug) ++ctx.triangle_index;
}

// Decodifica un vertice. Los enteros de posicion en modo through son pixeles;
// las UV enteras en through son coordenadas de texel (el GE no aplica escala
// ni offset al saltarse el pipeline de transformacion).
bool decode_vertex(const std::uint8_t *p, const VertexLayout &layout,
                   const TextureState &texture, const std::uint32_t *regs,
                   RVertex &out) {
    out = RVertex{};
    if (p == nullptr) return false;

    switch (layout.position_type) {
        case 1u:
            out.x = static_cast<float>(static_cast<std::int8_t>(p[layout.position_offset]));
            out.y = static_cast<float>(static_cast<std::int8_t>(p[layout.position_offset + 1u]));
            break;
        case 2u:
            out.x = static_cast<float>(static_cast<std::int16_t>(le16(p + layout.position_offset)));
            out.y = static_cast<float>(static_cast<std::int16_t>(le16(p + layout.position_offset + 2u)));
            break;
        case 3u: {
            const std::uint32_t x = le32(p + layout.position_offset);
            const std::uint32_t y = le32(p + layout.position_offset + 4u);
            std::memcpy(&out.x, &x, sizeof out.x);
            std::memcpy(&out.y, &y, sizeof out.y);
            break;
        }
        default:
            return false;
    }
    if (!std::isfinite(out.x) || !std::isfinite(out.y)) return false;
    if (std::fabs(out.x) > 1.0e6f || std::fabs(out.y) > 1.0e6f) return false;
    out.valid = true;

    if (layout.tc_type != 0u) {
        float u = 0.0f, v = 0.0f;
        switch (layout.tc_type) {
            case 1u:
                u = static_cast<float>(p[layout.tc_offset]);
                v = static_cast<float>(p[layout.tc_offset + 1u]);
                break;
            case 2u:
                u = static_cast<float>(le16(p + layout.tc_offset));
                v = static_cast<float>(le16(p + layout.tc_offset + 2u));
                break;
            case 3u: {
                const std::uint32_t ub = le32(p + layout.tc_offset);
                const std::uint32_t vb = le32(p + layout.tc_offset + 4u);
                std::memcpy(&u, &ub, sizeof u);
                std::memcpy(&v, &vb, sizeof v);
                break;
            }
            default:
                break;
        }
        if (layout.through) {
            out.u = u;
            out.v = v;
        } else {
            // Degradacion documentada: sin matrices se aplican al menos la
            // escala/offset de textura y se normalizan las UV enteras.
            if (layout.tc_type == 1u) {
                u *= 1.0f / 128.0f;
                v *= 1.0f / 128.0f;
            } else if (layout.tc_type == 2u) {
                u *= 1.0f / 32768.0f;
                v *= 1.0f / 32768.0f;
            }
            const float scale_u = float24(regs[0x48] & 0xFFFFFFu);
            const float scale_v = float24(regs[0x49] & 0xFFFFFFu);
            const float offset_u = float24(regs[0x4A] & 0xFFFFFFu);
            const float offset_v = float24(regs[0x4B] & 0xFFFFFFu);
            if (std::isfinite(scale_u) && std::isfinite(offset_u) &&
                std::isfinite(scale_v) && std::isfinite(offset_v) &&
                texture.width != 0u && texture.height != 0u) {
                out.u = (u * scale_u + offset_u) * static_cast<float>(texture.width);
                out.v = (v * scale_v + offset_v) * static_cast<float>(texture.height);
            }
        }
        out.has_uv = std::isfinite(out.u) && std::isfinite(out.v);
        if (std::getenv("PES6_GE_UV_TRACE") != nullptr) {
            static int n = 0;
            if (n < 24 && out.has_uv) {
                ++n;
                std::fprintf(stderr,
                             "[uv] tc=%u through=%d pos=%u col=%u u=%.3f v=%.3f "
                             "tex=%ux%u scale=%.3f/%.3f off=%.3f/%.3f\n",
                             layout.tc_type, layout.through ? 1 : 0, layout.position_type,
                             layout.color_type, out.u, out.v, texture.width, texture.height,
                             float24(regs[0x48] & 0xFFFFFFu), float24(regs[0x49] & 0xFFFFFFu),
                             float24(regs[0x4A] & 0xFFFFFFu), float24(regs[0x4B] & 0xFFFFFFu));
            }
        }
    }

    if (layout.color_type >= 4u) {
        std::uint8_t rgba[4]{};
        switch (layout.color_type) {
            case 4u:
                decode_ge16(static_cast<std::uint16_t>(le16(p + layout.color_offset)),
                            PixelFormat::Psm5650, rgba);
                break;
            case 5u:
                decode_ge16(static_cast<std::uint16_t>(le16(p + layout.color_offset)),
                            PixelFormat::Psm5551, rgba);
                break;
            case 6u:
                decode_ge16(static_cast<std::uint16_t>(le16(p + layout.color_offset)),
                            PixelFormat::Psm4444, rgba);
                break;
            case 7u:
                decode_ge32(le32(p + layout.color_offset), rgba);
                break;
            default:
                break;
        }
        out.color = Color8{rgba[0], rgba[1], rgba[2], rgba[3]};
        out.has_color = true;
    }
    return true;
}

// Decodifica `count` vertices desde VADDR (o desde los indices de IADDR si
// VTYPE lleva indices). Actualiza las direcciones para el siguiente PRIM.
bool decode_stream(std::uint32_t vaddr, std::uint32_t iaddr,
                   const VertexLayout &layout, const TextureState &texture,
                   const std::uint32_t *regs, std::uint32_t count,
                   std::vector<RVertex> &out, std::uint32_t &next_vaddr,
                   std::uint32_t &next_iaddr) {
    out.clear();
    if (layout.stride == 0u || count == 0u) return false;
    out.resize(count);
    const bool indexed = layout.index_type != 0u && iaddr != 0u;
    const std::uint32_t index_bytes = layout.index_type == 1u ? 1u
        : layout.index_type == 2u ? 2u : 0u;

    if (indexed && index_bytes != 0u) {
        const std::size_t needed = static_cast<std::size_t>(index_bytes) * count;
        const std::uint8_t *index_data = read_exact(iaddr, needed);
        bool any = false;
        for (std::uint32_t i = 0; i < count; ++i) {
            std::uint32_t index = 0;
            if (index_data != nullptr) {
                index = index_bytes == 1u
                    ? index_data[i]
                    : le16(index_data + static_cast<std::size_t>(i) * 2u);
            } else {
                const std::uint8_t *ip = read_exact(iaddr + i * index_bytes,
                                                    index_bytes);
                if (ip == nullptr) continue;
                index = index_bytes == 1u ? ip[0] : le16(ip);
            }
            const std::uint8_t *p = read_exact(vaddr + index * layout.stride,
                                               layout.stride);
            any |= decode_vertex(p, layout, texture, regs, out[i]);
        }
        next_vaddr = vaddr;
        next_iaddr = iaddr + static_cast<std::uint32_t>(needed);
        return any;
    }

    const std::size_t needed = static_cast<std::size_t>(layout.stride) * count;
    const std::uint8_t *stream = read_exact(vaddr, needed);
    bool any = false;
    for (std::uint32_t i = 0; i < count; ++i) {
        const std::uint8_t *p = stream != nullptr
            ? stream + static_cast<std::size_t>(i) * layout.stride
            : read_exact(vaddr + i * layout.stride, layout.stride);
        any |= decode_vertex(p, layout, texture, regs, out[i]);
    }
    next_vaddr = vaddr + static_cast<std::uint32_t>(needed);
    next_iaddr = iaddr;
    return any;
}

// Tipo de primitiva (bits 16-18) y numero de vertices (bits 0-15).
// Evidencia en ge_raster.hpp: 0x04060010 => tipo 6, 16 vertices.
std::uint32_t prim_type(std::uint32_t imm) { return (imm >> 16u) & 7u; }
std::uint32_t prim_count(std::uint32_t imm) { return imm & 0xFFFFu; }

void draw_primitive(DrawContext &ctx, std::uint32_t type,
                    const std::vector<RVertex> &vertices) {
    const std::uint32_t count = static_cast<std::uint32_t>(vertices.size());
    auto emit = [&](std::uint32_t ia, std::uint32_t ib, std::uint32_t ic) {
        const RVertex &a = vertices[ia];
        const RVertex &b = vertices[ib];
        const RVertex &c = vertices[ic];
        if (!a.valid || !b.valid || !c.valid) {
            ++g_stats.clipped_triangles;
            return;
        }
        raster_triangle(ctx, a, b, c);
    };

    ++g_stats.primitives;
    switch (type) {
        case 0u:  // puntos
            for (const auto &v : vertices)
                if (v.valid) raster_point(ctx, v);
            break;
        case 1u:  // lineas
            for (std::uint32_t i = 0; i + 1u < count; i += 2u)
                if (vertices[i].valid && vertices[i + 1u].valid)
                    raster_line(ctx, vertices[i], vertices[i + 1u]);
            break;
        case 2u:  // tira de lineas
            for (std::uint32_t i = 0; i + 1u < count; ++i)
                if (vertices[i].valid && vertices[i + 1u].valid)
                    raster_line(ctx, vertices[i], vertices[i + 1u]);
            break;
        case 3u:  // triangulos
            for (std::uint32_t i = 0; i + 2u < count; i += 3u)
                emit(i, i + 1u, i + 2u);
            break;
        case 4u:  // tira de triangulos
            for (std::uint32_t i = 0; i + 2u < count; ++i) {
                if ((i & 1u) == 0u) emit(i, i + 1u, i + 2u);
                else emit(i + 1u, i, i + 2u);
            }
            break;
        case 5u:  // abanico
            for (std::uint32_t i = 1u; i + 1u < count; ++i)
                emit(0u, i, i + 1u);
            break;
        case 6u: {  // rectangulos/sprites: dos vertices por rectangulo
            for (std::uint32_t i = 0; i + 1u < count; i += 2u) {
                const RVertex &p0 = vertices[i];
                const RVertex &p1 = vertices[i + 1u];
                if (!p0.valid || !p1.valid) continue;
                const bool p0_left = p0.x <= p1.x;
                const bool p0_top = p0.y <= p1.y;
                const float left = std::min(p0.x, p1.x);
                const float right = std::max(p0.x, p1.x);
                const float top = std::min(p0.y, p1.y);
                const float bottom = std::max(p0.y, p1.y);
                RVertex tl, tr, bl, br;
                tl.x = left; tl.y = top;
                tr.x = right; tr.y = top;
                bl.x = left; bl.y = bottom;
                br.x = right; br.y = bottom;
                tl.valid = tr.valid = bl.valid = br.valid = true;
                const bool has_uv = p0.has_uv && p1.has_uv;
                if (has_uv) {
                    const float u_left = p0_left ? p0.u : p1.u;
                    const float u_right = p0_left ? p1.u : p0.u;
                    const float v_top = p0_top ? p0.v : p1.v;
                    const float v_bottom = p0_top ? p1.v : p0.v;
                    tl.u = bl.u = u_left;
                    tr.u = br.u = u_right;
                    tl.v = tr.v = v_top;
                    bl.v = br.v = v_bottom;
                    tl.has_uv = tr.has_uv = bl.has_uv = br.has_uv = true;
                }
                const bool has_color = p0.has_color || p1.has_color;
                if (has_color) {
                    const Color8 color = p0.has_color ? p0.color : p1.color;
                    tl.color = tr.color = bl.color = br.color = color;
                    tl.has_color = tr.has_color = bl.has_color = br.has_color = true;
                }
                raster_triangle(ctx, tl, tr, br);
                raster_triangle(ctx, tl, br, bl);
            }
            break;
        }
        default:
            break;
    }
}

struct Segment {
    const std::uint8_t *data = nullptr;
    std::size_t length = 0;
    std::size_t pc = 0;
};

bool segment_word(const Segment &s, std::uint32_t &word) {
    if (s.data == nullptr || s.pc + 4u > s.length) return false;
    std::memcpy(&word, s.data + s.pc, 4u);
    return true;
}

// Evita copiar registros y preparar el target en listas que solo son estado.
bool list_may_draw(const std::uint8_t *cmds, std::size_t len) {
    bool flow = false;
    const std::size_t words = len / 4u;
    for (std::size_t i = 0; i < words; ++i) {
        const std::uint8_t op = cmds[i * 4u + 3u];
        if (op == 0x04u) return true;
        if (op == 0x08u || op == 0x0Au) flow = true;
    }
    return flow;
}

}  // namespace

void ge_raster_set_memory_reader(GeMemoryReader reader, void *user) {
    g_reader = reader;
    g_reader_user = user;
}

const GeRasterStats &ge_raster_last_stats() { return g_stats; }

void ge_raster_set_gpu(GpuBackend *gpu) { g_gpu = gpu; }
GpuBackend *ge_raster_gpu() { return g_gpu; }

void ge_raster_list(GeState &state, const std::uint8_t *cmds, std::size_t len,
                    std::uint32_t fb_addr, std::uint32_t fb_stride,
                    std::uint32_t fb_format, std::uint8_t *vram,
                    std::size_t vram_size) {
    g_stats = GeRasterStats{};
    if (cmds == nullptr || len < 4u || vram == nullptr || fb_stride == 0u) return;
    if (!list_may_draw(cmds, len)) return;

    Target target;
    target.data = vram;
    target.size = vram_size;
    target.base = fb_addr;
    target.stride = fb_stride;
    target.format = fb_format;
    target.bpp = fb_format == 3u ? 4u : 2u;
    target.width = std::min(kScreenWidth, fb_stride);
    target.height = kScreenHeight;
    if (target.base + static_cast<std::size_t>(target.height) * target.stride * target.bpp >
        vram_size) {
        return;
    }

    // Copia local de los registros: la lista puede seguir cambiandolos y el
    // estado global no debe modificarse desde el rasterizador.
    std::uint32_t regs[256];
    std::memcpy(regs, state.regs, sizeof regs);

    VertexLayout layout;
    bool layout_ok = build_layout(regs[0x12] & 0x00FFFFFFu, layout);

    const Config &cfg = config();
    DrawContext ctx;
    ctx.cfg = &cfg;
    ctx.target = &target;
    ctx.debug = cfg.debug_colors;
    if (g_gpu != nullptr && !cfg.debug_colors) {
        ctx.gpu = g_gpu;
    }
    bool flat_override = cfg.have_flat;
    Color8 flat = cfg.flat;
    g_stats.used_debug_color = false;
    g_stats.used_vertex_color = false;
    g_stats.used_texture_color = false;

    g_base_reg = regs[0x10] & 0x00FFFFFFu;
    Segment current{cmds, len, 0u};
    std::vector<Segment> returns;
    std::uint32_t vaddr = guest_address_for(regs[0x01] & 0x00FFFFFFu);
    std::uint32_t iaddr = 0u;
    TextureCache texture_cache;
    GpuTexCache gpu_cache;
    std::uint32_t gpu_key = 0xFFFFFFFFu;
    std::vector<RVertex> vertices;
    std::vector<std::uint32_t> colors_seen;
    const bool trace = std::getenv("PES6_GE_RASTER_TRACE") != nullptr;
    bool logged_transform = false;
    Sampler sampler;

    std::uint32_t processed = 0;
    while (processed++ < kMaxCommands) {
        std::uint32_t word = 0;
        if (!segment_word(current, word)) {
            if (!returns.empty()) {
                current = returns.back();
                returns.pop_back();
                continue;
            }
            break;
        }
        current.pc += 4u;

        const std::uint32_t opcode = word >> 24u;
        const std::uint32_t imm = word & 0x00FFFFFFu;
        regs[opcode] = imm;
        if (opcode == 0x10u) g_base_reg = imm;
        if (trace) {
            std::fprintf(stderr, "[raster-trace] op=%02X imm=%06X pc=%zu\n", opcode,
                         imm, current.pc - 4u);
        }

        switch (opcode) {
            case 0x08u: {  // JUMP
                const std::uint32_t target_addr = guest_address_for(imm);
                const std::uint8_t *data = nullptr;
                std::size_t length = 0;
                if (!resolve_segment(target_addr, cmds, len, data, length)) {
                    if (trace) {
                        std::fprintf(stderr,
                                     "[raster-trace] JUMP 0x%08X no resuelto\n",
                                     target_addr);
                    }
                    g_stats.ended = true;
                    return;
                }
                if (trace) {
                    std::uint32_t first = 0;
                    std::memcpy(&first, data, 4u);
                    std::fprintf(stderr,
                                 "[raster-trace] JUMP -> 0x%08X (base=%06X) len=%zu primera=%08X\n",
                                 target_addr, g_base_reg, length, first);
                }
                current = Segment{data, length, 0u};
                if (++g_stats.jumps > kMaxJumps) return;
                break;
            }
            case 0x0Au: {  // CALL
                const std::uint32_t target_addr = guest_address_for(imm);
                const std::uint8_t *data = nullptr;
                std::size_t length = 0;
                if (!resolve_segment(target_addr, cmds, len, data, length)) {
                    g_stats.ended = true;
                    return;
                }
                if (returns.size() >= kMaxJumps) return;
                returns.push_back(current);
                current = Segment{data, length, 0u};
                break;
            }
            case 0x0Bu:  // RET
                if (!returns.empty()) {
                    current = returns.back();
                    returns.pop_back();
                }
                break;
            case 0x0Cu:  // END
            case 0x0Fu:  // FINISH
                g_stats.ended = true;
                return;
            case 0x12u:  // VTYPE
                layout_ok = build_layout(imm, layout);
                break;
            case 0x01u:  // VADDR
                vaddr = guest_address_for(imm);
                break;
            case 0x02u:  // IADDR
                iaddr = guest_address_for(imm);
                break;
            case 0x04u: {  // PRIM
                if (!layout_ok) break;
                const std::uint32_t type = prim_type(imm);
                const std::uint32_t count = prim_count(imm);
                if (trace) {
                    std::fprintf(stderr,
                                 "[raster-trace] PRIM type=%u count=%u vaddr=%06X "
                                 "stride=%u through=%d index=%u\n",
                                 type, count, vaddr, layout.stride,
                                 layout.through ? 1 : 0, layout.index_type);
                }
                if (count == 0u) break;

                const TextureState texture = texture_state(regs);
                sampler.rgba = nullptr;
                sampler.width = texture.width;
                sampler.height = texture.height;
                // TWRAP: bits 0-1 = modo U, bits 8-9 = modo V (0 repetir,
                // 1 clamp, 2 espejo).
                const std::uint32_t wrap = regs[0xC7];
                sampler.wrap_u = twrap_u(wrap);
                sampler.wrap_v = twrap_v(wrap);
                sampler.linear = ((regs[0xC6] & 1u) != 0u) || ((regs[0xC6] & 0x100u) != 0u);
                bool tex_ready = false;
                std::uint32_t gpu_tex = 0;
                if (texture.valid) {
                    if (ctx.gpu != nullptr) {
                        gpu_tex = gpu_texture_handle(texture, gpu_cache);
                        tex_ready = gpu_tex != 0u;
                    } else if (prepare_texture(texture, texture_cache)) {
                        sampler.rgba = &texture_cache.rgba;
                        tex_ready = true;
                    }
                    if (tex_ready) {
                        g_stats.textured_primitives++;
                        g_stats.used_texture_color = true;
                        if (g_stats.texture_width == 0u) {
                            g_stats.texture_width = texture.width;
                            g_stats.texture_height = texture.height;
                            g_stats.texture_format = texture.format;
                            g_stats.texture_swizzled = texture.swizzled;
                        }
                    } else {
                        g_stats.unsupported_textures++;
                    }
                } else if (texture.unsupported) {
                    g_stats.unsupported_textures++;
                }
                if (!layout.through && !logged_transform) {
                    logged_transform = true;
                    g_stats.transform_ignored = 1;
                    std::fprintf(stderr,
                                 "[raster] VTYPE sin through (0x%06X): matrices no "
                                 "soportadas, se degrada a coordenadas de pantalla\n",
                                 regs[0x12] & 0x00FFFFFFu);
                }

                std::uint32_t next_vaddr = vaddr;
                std::uint32_t next_iaddr = iaddr;
                if (!decode_stream(vaddr, iaddr, layout, texture, regs, count,
                                   vertices, next_vaddr, next_iaddr)) {
                    break;
                }
                g_stats.vertices += count;
                if (layout.index_type != 0u) g_stats.index_primitives++;
                vaddr = next_vaddr;
                iaddr = next_iaddr;
                if (trace) {
                    for (std::uint32_t i = 0; i < count && i < 4u; ++i) {
                        const RVertex &v = vertices[i];
                        std::fprintf(stderr,
                                     "[raster-trace]   v%u=(%.1f,%.1f) uv=(%.2f,%.2f) "
                                     "color=%02X%02X%02X%02X valid=%d c=%d\n",
                                     i, v.x, v.y, v.u, v.v, v.color.r, v.color.g,
                                     v.color.b, v.color.a, v.valid ? 1 : 0,
                                     v.has_color ? 1 : 0);
                    }
                }

                std::uint32_t colored = 0;
                for (const auto &v : vertices) {
                    if (!v.has_color) continue;
                    const std::uint32_t packed =
                        static_cast<std::uint32_t>(v.color.r) |
                        (static_cast<std::uint32_t>(v.color.g) << 8u) |
                        (static_cast<std::uint32_t>(v.color.b) << 16u) |
                        (static_cast<std::uint32_t>(v.color.a) << 24u);
                    if (g_stats.first_vertex_color == 0u &&
                        g_stats.distinct_vertex_colors == 0u)
                        g_stats.first_vertex_color = packed;
                    if (std::find(colors_seen.begin(), colors_seen.end(), packed) ==
                        colors_seen.end()) {
                        if (colors_seen.size() < 64u) colors_seen.push_back(packed);
                        g_stats.distinct_vertex_colors =
                            static_cast<std::uint32_t>(colors_seen.size());
                    }
                    if (v.color.a != 0u) ++colored;
                }
                if (colored != 0u) {
                    g_stats.colored_primitives++;
                    g_stats.used_vertex_color = true;
                } else if (!tex_ready) {
                    g_stats.uncolored_primitives++;
                }

                ctx.use_texture = tex_ready;
                ctx.sampler = sampler;
                ctx.use_ambient = true;
                ctx.ambient = Color8{static_cast<std::uint8_t>(regs[0x55] & 0xFFu),
                                     static_cast<std::uint8_t>((regs[0x55] >> 8u) & 0xFFu),
                                     static_cast<std::uint8_t>((regs[0x55] >> 16u) & 0xFFu),
                                     static_cast<std::uint8_t>(regs[0x58] & 0xFFu)};
                ctx.tex_replace = (regs[0xC9] & 7u) == 3u;
                ctx.blend = (regs[0x21] & 1u) != 0u;
                if (flat_override) {
                    // PES6_GE_RASTER_FLAT fuerza un color de prueba, como antes.
                    for (auto &v : vertices) {
                        v.color = flat;
                        v.has_color = true;
                    }
                }
                if (ctx.gpu != nullptr) {
                    // Destino: el buffer de dibujo del propio GE (FBP/FBW/PSM). Si
                    // la lista no lo fijo, se usa el framebuffer de pantalla.
                    std::uint32_t key = fb_addr, stride_px = fb_stride, fmt = fb_format;
                    if ((regs[0x9D] & 0xFFFFu) != 0u) {
                        const std::uint32_t full = (regs[0x9C] & 0x00FFFFFFu) |
                                                   ((regs[0x9D] & 0x00FF0000u) << 8u);
                        const std::uint32_t canon = full & 0x1FFFFFFFu;
                        if (canon >= 0x04000000u && canon < 0x04800000u) key = canon - 0x04000000u;
                        else if (canon >= 0x08000000u && canon < 0x0A000000u) key = canon - 0x08000000u;
                        stride_px = regs[0x9D] & 0xFFFFu;
                        fmt = regs[0xD2] & 3u;
                    }
                    if (key != gpu_key) {
                        g_gpu->begin_target(key, stride_px, fmt);
                        gpu_key = key;
                    }
                    GpuDrawState &gs = ctx.gstate;
                    gs = GpuDrawState{};
                    const bool clear_mode = (regs[0xD3] & 1u) != 0u;
                    // El bit de clear (0xD3 & 1) solo debe saltarse el blend,
                    // no la textura: el raster CPU texturiza siempre y si aqui
                    // se apaga, el texto/UI sale como bloques de color plano.
                    gs.texture = tex_ready ? gpu_tex : 0u;
                    ctx.gtex_w = texture.width;
                    ctx.gtex_h = texture.height;
                    const std::uint32_t tfunc = regs[0xC9] & 7u;
                    gs.tex_func = static_cast<std::uint8_t>(tfunc <= 4u ? tfunc : 0u);
                    gs.tex_alpha = true;  // como la ruta CPU (alfa de textura siempre)
                    gs.tex_env = regs[0xCA] & 0x00FFFFFFu;
                    gs.wrap_u = twrap_u(regs[0xC7]);
                    gs.wrap_v = twrap_v(regs[0xC7]);
                    gs.clamp_u = gs.wrap_u == 1u;
                    gs.clamp_v = gs.wrap_v == 1u;
                    gs.linear = (regs[0xC6] & 1u) != 0u;
                    // El estado se lee siempre, como la ruta CPU: el bit de
                    // clear no debe cambiar blend/alpha test de los draws.
                    gs.blend = (regs[0x21] & 1u) != 0u;
                    gs.blend_src = static_cast<std::uint8_t>(regs[0xDF] & 0xFu);
                    gs.blend_dst = static_cast<std::uint8_t>((regs[0xDF] >> 4u) & 0xFu);
                    gs.blend_eq = static_cast<std::uint8_t>((regs[0xDF] >> 8u) & 7u);
                    gs.blend_fix_a = regs[0xE0] & 0x00FFFFFFu;
                    gs.blend_fix_b = regs[0xE1] & 0x00FFFFFFu;
                    gs.alpha_test = (regs[0x22] & 1u) != 0u;
                    gs.atest_func = static_cast<std::uint8_t>(regs[0xDB] & 7u);
                    gs.atest_ref = static_cast<std::uint8_t>((regs[0xDB] >> 8u) & 0xFFu);
                    (void)clear_mode;
                    const std::int32_t sx0 = static_cast<std::int32_t>(regs[0xD4] & 0x3FFu);
                    const std::int32_t sy0 = static_cast<std::int32_t>((regs[0xD4] >> 10u) & 0x3FFu);
                    const std::int32_t sx1 = static_cast<std::int32_t>(regs[0xD5] & 0x3FFu);
                    const std::int32_t sy1 = static_cast<std::int32_t>((regs[0xD5] >> 10u) & 0x3FFu);
                    if (sx1 > sx0 && sy1 > sy0 && !(sx0 == 0 && sy0 == 0 && sx1 >= 479 && sy1 >= 271)) {
                        gs.scissor = true;
                        gs.sc_x0 = sx0; gs.sc_y0 = sy0; gs.sc_x1 = sx1; gs.sc_y1 = sy1;
                    }
                }
                draw_primitive(ctx, type, vertices);
                break;
            }
            default:
                break;
        }
    }
}

}  // namespace pes6::ge

#include "ge/ge_raster.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace pes6::ge {
namespace {

constexpr std::uint32_t kScreenWidth = 512;
constexpr std::uint32_t kScreenHeight = 272;
constexpr std::size_t kMaxNestedBytes = 0x10000u;   // 64 KB por sublista
constexpr std::uint32_t kMaxCommands = 1u << 20;    // tope anti-bucle
constexpr std::uint32_t kMaxJumps = 64;

GeMemoryReader g_reader = nullptr;
void *g_reader_user = nullptr;
GeRasterStats g_stats;

struct Color8 {
    std::uint8_t r = 255, g = 255, b = 255, a = 255;
};

struct Config {
    bool debug_colors = true;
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

// Paleta de depuracion (solo cuando el color plano medido es transparente).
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

const std::uint8_t *read_exact(std::uint32_t address, std::size_t length) {
    if (g_reader == nullptr || length == 0u) return nullptr;
    return g_reader(g_reader_user, address, length);
}

// Los registros de direccion del GE solo guardan 24 bits. Los datos de PES 6
// viven en RAM (0x08......) o, para algunas listas, en EDRAM (0x04......); se
// elige la region donde la palabra es legible. Si ninguna responde se asume RAM.
std::uint32_t guest_address_for(std::uint32_t imm) {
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

// Valor de pixel para el framebuffer del guest.
std::uint32_t encode_color(const Color8 &c, std::uint32_t format) {
    const std::uint32_t r5 = c.r >> 3, g5 = c.g >> 3, b5 = c.b >> 3;
    const std::uint32_t r4 = c.r >> 4, g4 = c.g >> 4, b4 = c.b >> 4, a4 = c.a >> 4;
    switch (format) {
        case 0u:  // 565
            return (r5 << 11) | ((c.g >> 2) << 5) | b5;
        case 1u:  // 5551 (ABBBBBGGGGGRRRRR, igual que ge_formats)
            return r5 | (g5 << 5) | (b5 << 10) | (c.a >= 128 ? 0x8000u : 0u);
        case 2u:  // 4444
            return (r4 << 12) | (g4 << 8) | (b4 << 4) | a4;
        default:  // 8888 (RGBA en memoria)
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
    if (t.bpp == 2u) {
        t.data[offset] = static_cast<std::uint8_t>(value & 0xFFu);
        t.data[offset + 1] = static_cast<std::uint8_t>((value >> 8) & 0xFFu);
    } else {
        t.data[offset] = static_cast<std::uint8_t>(value & 0xFFu);
        t.data[offset + 1] = static_cast<std::uint8_t>((value >> 8) & 0xFFu);
        t.data[offset + 2] = static_cast<std::uint8_t>((value >> 16) & 0xFFu);
        t.data[offset + 3] = static_cast<std::uint8_t>((value >> 24) & 0xFFu);
    }
    return true;
}

float edge(float ax, float ay, float bx, float by, float px, float py) {
    return (px - ax) * (by - ay) - (py - ay) * (bx - ax);
}

void raster_triangle(Target &target, float x0, float y0, float x1, float y1,
                     float x2, float y2, std::uint32_t pixel) {
    const float area = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0);
    if (!std::isfinite(area) || std::fabs(area) < 1.0e-6f) {
        ++g_stats.clipped_triangles;
        return;
    }
    const float min_x = std::min({x0, x1, x2});
    const float max_x = std::max({x0, x1, x2});
    const float min_y = std::min({y0, y1, y2});
    const float max_y = std::max({y0, y1, y2});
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
    for (int y = start_y; y <= end_y; ++y) {
        const float py = static_cast<float>(y) + 0.5f;
        for (int x = start_x; x <= end_x; ++x) {
            const float px = static_cast<float>(x) + 0.5f;
            const float w0 = edge(x1, y1, x2, y2, px, py);
            const float w1 = edge(x2, y2, x0, y0, px, py);
            const float w2 = edge(x0, y0, x1, y1, px, py);
            const bool inside = positive ? (w0 <= 0.0f && w1 <= 0.0f && w2 <= 0.0f)
                                         : (w0 >= 0.0f && w1 >= 0.0f && w2 >= 0.0f);
            if (!inside) continue;
            if (write_pixel(target, x, y, pixel)) ++written;
        }
    }
    ++g_stats.triangles;
    g_stats.pixels += written;
}

struct ScreenVertex {
    float x = 0.0f;
    float y = 0.0f;
    bool valid = false;
};

bool decode_vertex(const std::uint8_t *p, const VertexLayout &layout,
                   ScreenVertex &out) {
    out = ScreenVertex{};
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
            std::uint32_t x = le32(p + layout.position_offset);
            std::uint32_t y = le32(p + layout.position_offset + 4u);
            std::memcpy(&out.x, &x, sizeof out.x);
            std::memcpy(&out.y, &y, sizeof out.y);
            break;
        }
        default:
            return false;
    }
    out.valid = std::isfinite(out.x) && std::isfinite(out.y);
    return out.valid;
}

// Decodifica `count` vertices a partir de `vaddr` y los deja en `out`.
bool decode_stream(std::uint32_t vaddr, const VertexLayout &layout,
                   std::uint32_t count, std::vector<ScreenVertex> &out) {
    if (layout.stride == 0u || count == 0u) return false;
    out.assign(count, ScreenVertex{});
    const std::size_t needed = static_cast<std::size_t>(layout.stride) * count;
    const std::uint8_t *stream = read_exact(vaddr, needed);
    bool any = false;
    for (std::uint32_t i = 0; i < count; ++i) {
        const std::uint8_t *p = stream != nullptr
            ? stream + static_cast<std::size_t>(i) * layout.stride
            : read_exact(vaddr + i * layout.stride, layout.stride);
        any |= decode_vertex(p, layout, out[i]);
    }
    return any;
}

// 0xE2-0xE5: RGBA4444 medido en el codigo generado del juego. Devuelve true si
// el inmediato describe un color visible (alfa y algun canal RGB != 0).
bool decode_material_color(std::uint32_t imm, Color8 &out) {
    const std::uint32_t a = imm & 0xFu;
    const std::uint32_t r = (imm >> 12u) & 0xFu;
    const std::uint32_t g = (imm >> 8u) & 0xFu;
    const std::uint32_t b = (imm >> 4u) & 0xFu;
    if (a == 0u || (r | g | b) == 0u) return false;
    out = Color8{static_cast<std::uint8_t>(r * 17u),
                 static_cast<std::uint8_t>(g * 17u),
                 static_cast<std::uint8_t>(b * 17u), 255};
    return true;
}

std::uint32_t pixel_color(const Color8 &flat, bool debug, std::uint64_t index,
                          std::uint32_t target_format) {
    const Color8 color = debug ? kDebugPalette[index & 7u] : flat;
    return encode_color(color, target_format);
}

// Tipo de primitiva (bits 16-18) y numero de vertices (bits 0-15).
// Evidencia en ge_raster.hpp: 0x04060010 => tipo 6, 16 vertices.
std::uint32_t prim_type(std::uint32_t imm) { return (imm >> 16u) & 7u; }
std::uint32_t prim_count(std::uint32_t imm) { return imm & 0xFFFFu; }

void draw_primitive(std::uint32_t type, std::uint32_t count,
                    const VertexLayout &layout, std::uint32_t vaddr,
                    const Color8 &flat, bool debug, Target &target) {
    std::vector<ScreenVertex> vertices;
    if (!decode_stream(vaddr, layout, count, vertices)) return;
    g_stats.vertices += count;
    static const bool trace = std::getenv("PES6_GE_RASTER_TRACE") != nullptr;
    if (trace) {
        for (std::uint32_t i = 0; i < count && i < 8u; ++i) {
            std::fprintf(stderr, "[raster-trace]   v%u=(%.1f,%.1f) valid=%d\n", i,
                         vertices[i].x, vertices[i].y, vertices[i].valid ? 1 : 0);
        }
    }

    std::uint64_t tri_index = 0;
    auto emit = [&](std::uint32_t ia, std::uint32_t ib, std::uint32_t ic) {
        const ScreenVertex &a = vertices[ia];
        const ScreenVertex &b = vertices[ib];
        const ScreenVertex &c = vertices[ic];
        if (!a.valid || !b.valid || !c.valid) {
            ++g_stats.clipped_triangles;
            return;
        }
        const std::uint32_t pixel =
            pixel_color(flat, debug, tri_index++, target.format);
        raster_triangle(target, a.x, a.y, b.x, b.y, c.x, c.y, pixel);
    };

    ++g_stats.primitives;
    switch (type) {
        case 1u:  // tira de triangulos (alias pedido por la tarea)
        case 4u:  // TRIANGLE_STRIP real del GE
            for (std::uint32_t i = 0; i + 2u < count; ++i) {
                if ((i & 1u) == 0u) emit(i, i + 1u, i + 2u);
                else emit(i + 1u, i, i + 2u);
            }
            break;
        case 2u:  // abanico (alias pedido por la tarea)
        case 5u:  // TRIANGLE_FAN real del GE
            for (std::uint32_t i = 1u; i + 1u < count; ++i) emit(0u, i, i + 1u);
            break;
        case 6u:  // rectangulos/sprites: dos vertices por rectangulo
            for (std::uint32_t i = 0; i + 1u < count; i += 2u) {
                const ScreenVertex &p0 = vertices[i];
                const ScreenVertex &p1 = vertices[i + 1u];
                if (!p0.valid || !p1.valid) continue;
                const float x0 = std::min(p0.x, p1.x), x1 = std::max(p0.x, p1.x);
                const float y0 = std::min(p0.y, p1.y), y1 = std::max(p0.y, p1.y);
                const std::uint32_t pix0 =
                    pixel_color(flat, debug, tri_index++, target.format);
                raster_triangle(target, x0, y0, x1, y0, x1, y1, pix0);
                const std::uint32_t pix1 =
                    pixel_color(flat, debug, tri_index++, target.format);
                raster_triangle(target, x0, y0, x1, y1, x0, y1, pix1);
            }
            break;
        default:  // 0/3: triangulos (el 0 es el alias de la tarea; el 3 es el GE)
            for (std::uint32_t i = 0; i + 2u < count; i += 3u) emit(i, i + 1u, i + 2u);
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

}  // namespace

void ge_raster_set_memory_reader(GeMemoryReader reader, void *user) {
    g_reader = reader;
    g_reader_user = user;
}

const GeRasterStats &ge_raster_last_stats() { return g_stats; }

void ge_raster_list(GeState &state, const std::uint8_t *cmds, std::size_t len,
                    std::uint32_t fb_addr, std::uint32_t fb_stride,
                    std::uint32_t fb_format, std::uint8_t *vram,
                    std::size_t vram_size) {
    g_stats = GeRasterStats{};
    if (cmds == nullptr || len < 4u || vram == nullptr || fb_stride == 0u) return;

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
    Color8 flat = cfg.have_flat ? cfg.flat : Color8{255, 255, 255, 255};
    bool have_flat = cfg.have_flat;
    g_stats.used_debug_color = false;

    Segment current{cmds, len, 0u};
    std::vector<Segment> returns;
    std::uint32_t vaddr = guest_address_for(regs[0x01] & 0x00FFFFFFu);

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
        static const bool trace = std::getenv("PES6_GE_RASTER_TRACE") != nullptr;
        if (trace) {
            std::fprintf(stderr, "[raster-trace] op=%02X imm=%06X pc=%zu\n", opcode,
                         imm, current.pc - 4u);
        }

        switch (opcode) {
            case 0x08u: {  // JUMP (la tarea lo llamaba CALL)
                const std::uint32_t target_addr = guest_address_for(imm);
                const std::uint8_t *data = nullptr;
                std::size_t length = 0;
                if (!resolve_segment(target_addr, cmds, len, data, length)) {
                    g_stats.ended = true;
                    return;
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
            case 0xE2u:
            case 0xE3u:
            case 0xE4u:
            case 0xE5u: {
                // El color plano se toma de la propia lista ejecutada; si los
                // cuatro comandos son transparentes/negros se usa la paleta de
                // depuracion para que un clear negro siga siendo visible.
                Color8 candidate;
                if (!have_flat && decode_material_color(imm, candidate)) {
                    flat = candidate;
                    have_flat = true;
                }
                break;
            }
            case 0x04u: {  // PRIM
                if (!layout_ok) break;
                const std::uint32_t type = prim_type(imm);
                const std::uint32_t count = prim_count(imm);
                const bool debug_color = cfg.debug_colors && !have_flat;
                if (debug_color) g_stats.used_debug_color = true;
                if (trace) {
                    std::fprintf(stderr,
                                 "[raster-trace] PRIM type=%u count=%u vaddr=%06X "
                                 "stride=%u through=%d ok=%d\n",
                                 type, count, vaddr, layout.stride,
                                 layout.through ? 1 : 0, layout_ok ? 1 : 0);
                }
                if (count != 0u) {
                    draw_primitive(type, count, layout, vaddr, flat, debug_color,
                                   target);
                    vaddr += count * layout.stride;
                }
                break;
            }
            default:
                break;
        }
    }
}

}  // namespace pes6::ge

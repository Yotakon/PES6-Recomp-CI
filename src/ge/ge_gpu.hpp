// Backend GPU del GE: el rasterizador (ge_raster.cpp) ya no escribe pixeles en
// la memoria del guest; entrega triangulos con su estado (textura, blend, test
// alfa, scissor) a un `GpuBackend` que los dibuja con Vulkan en una imagen por
// framebuffer. Esta cabecera no depende de Vulkan para que el decodificador de
// listas se compile y se pruebe en cualquier host.
#pragma once

#include <cstddef>
#include <cstdint>

namespace pes6::ge {

struct GpuVertex {
    float x = 0.0f, y = 0.0f;   // pixeles del framebuffer logico 512x272
    float u = 0.0f, v = 0.0f;   // normalizadas (0..1) respecto a la textura
    std::uint32_t rgba = 0xFFFFFFFFu;  // R en el byte bajo
};

struct GpuDrawState {
    std::uint32_t texture = 0;      // 0 = sin textura
    std::uint8_t tex_func = 0;      // TFUNC: 0 modulate,1 decal,2 blend,3 replace,4 add
    bool tex_alpha = true;          // TCC: la textura aporta alfa
    std::uint32_t tex_env = 0;      // color de entorno (TEXENV) RGB, R en byte bajo
    bool blend = false;
    std::uint8_t blend_eq = 0;      // 0 add,1 sub,2 rsub,3 min,4 max,5 abs
    std::uint8_t blend_src = 2;     // factor origen (codigo GE 0..10)
    std::uint8_t blend_dst = 3;     // factor destino (codigo GE 0..10)
    std::uint32_t blend_fix_a = 0;  // colores fijos RGB (R en byte bajo)
    std::uint32_t blend_fix_b = 0;
    bool alpha_test = false;
    std::uint8_t atest_func = 1;    // 0 never,1 always,2 eq,3 ne,4 lt,5 le,6 gt,7 ge
    std::uint8_t atest_ref = 0;
    bool clamp_u = false, clamp_v = false;
    bool linear = false;
    bool scissor = false;
    std::int32_t sc_x0 = 0, sc_y0 = 0, sc_x1 = 511, sc_y1 = 271;  // inclusivo
};

class GpuBackend {
public:
    virtual ~GpuBackend() = default;

    // Elige el framebuffer destino (offset dentro de su region, stride en
    // pixeles, formato 0..3). Crea la imagen si no existe.
    virtual void begin_target(std::uint32_t address, std::uint32_t stride,
                              std::uint32_t format) = 0;

    // Textura ya subida con esa clave de contenido (0 si no esta).
    virtual std::uint32_t find_texture(std::uint64_t key) = 0;
    // Sube una textura RGBA8 (R,G,B,A por texel, filas de arriba abajo).
    virtual std::uint32_t create_texture(std::uint64_t key, std::uint32_t w,
                                         std::uint32_t h,
                                         const std::uint8_t *rgba) = 0;

    // `count` multiplo de 3.
    virtual void draw_triangles(const GpuDrawState &state, const GpuVertex *v,
                                std::size_t count) = 0;
};

// Instala (o quita con nullptr) el backend. Con backend instalado el
// rasterizador de CPU no escribe en la memoria del guest.
void ge_raster_set_gpu(GpuBackend *gpu);
[[nodiscard]] GpuBackend *ge_raster_gpu();

}  // namespace pes6::ge

// Backend GPU del GE: el rasterizador (ge_raster.cpp) ya no escribe pixeles en
// la memoria del guest; entrega triangulos con su estado (textura, blend, test
// alfa, scissor) a un `GpuBackend` que los dibuja con Vulkan en una imagen por
// framebuffer. Esta cabecera no depende de Vulkan para que el decodificador de
// listas se compile y se pruebe en cualquier host.
#pragma once

#include <cstddef>
#include <cstdint>

namespace pes6::ge {

// TWRAP (0xC7): modo de coordenada por eje. Los dos bits bajos son U (S) y
// los bits 8-9 V (T): 0 = repetir, 1 = clamp, 2 = espejo. El valor 3 esta
// reservado y se trata como clamp (igual que la ruta CPU).
constexpr std::uint8_t twrap_u(std::uint32_t twrap) {
    return ((twrap & 3u) == 2u) ? 2u : (((twrap & 1u) != 0u) ? 1u : 0u);
}
constexpr std::uint8_t twrap_v(std::uint32_t twrap) {
    return twrap_u(twrap >> 8u);
}

// Aplica un modo TWRAP a una coordenada entera y devuelve el indice dentro de
// [0, dimension). 0 repite, 1 recorta (clamp) y 2 refleja.
constexpr unsigned wrap_coord(int value, std::uint32_t dimension, std::uint8_t mode) {
    if (dimension == 0u) return 0u;
    if (mode == 2u) {  // espejo
        const int period = static_cast<int>(dimension) * 2;
        int result = value % period;
        if (result < 0) result += period;
        if (result >= static_cast<int>(dimension)) result = period - 1 - result;
        return static_cast<unsigned>(result);
    }
    if (mode == 0u) {  // repetir
        if ((dimension & (dimension - 1u)) == 0u)
            return static_cast<unsigned>(value) & (dimension - 1u);
        int result = value % static_cast<int>(dimension);
        if (result < 0) result += static_cast<int>(dimension);
        return static_cast<unsigned>(result);
    }
    return static_cast<unsigned>(
        value < 0 ? 0 : (value >= static_cast<int>(dimension)
                             ? static_cast<int>(dimension) - 1
                             : value));
}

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
    bool clamp_u = false, clamp_v = false;  // compatibilidad: wrap_* == 1
    // TWRAP (0xC7): 0 repetir, 1 clamp, 2 espejo. Si queda a 0 se usan
    // clamp_u/clamp_v (asi el estado por defecto sigue siendo el de antes).
    std::uint8_t wrap_u = 0, wrap_v = 0;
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

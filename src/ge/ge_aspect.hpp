// Ajuste de la imagen de la PSP en la pantalla del host.
//
// La PSP presenta 480x272 (30:17, ~16:9) dentro de un buffer de 512 px de
// stride. En
// pantallas con otra relacion de aspecto hay que elegir:
//   * "fit"     (por defecto): imagen completa y centrada (bandas negras).
//   * "fill"    : llena la pantalla recortando arriba/abajo.
//   * "stretch" : llena la pantalla deformando la imagen.
//
// Es una funcion pura (sin Vulkan) para poder probarla sin dispositivo:
// `tools/ge_aspect_test.cpp`.
#pragma once

#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace pes6::ge {

struct FitRect {
    std::int32_t x = 0;
    std::int32_t y = 0;
    std::int32_t w = 0;
    std::int32_t h = 0;
};

// `mode` nulo = `PES6_PRESENT_MODE` o "fit" si no esta definida.
inline FitRect fit_aspect(std::uint32_t src_w, std::uint32_t src_h,
                          std::uint32_t dst_w, std::uint32_t dst_h,
                          const char *mode = nullptr) {
    if (src_w == 0u || src_h == 0u || dst_w == 0u || dst_h == 0u) return {};
    if (mode == nullptr) {
        const char *env = std::getenv("PES6_PRESENT_MODE");
        mode = env != nullptr ? env : "fit";
    }
    if (std::strcmp(mode, "stretch") == 0) {  // ocupa todo (deforma la imagen)
        return {0, 0, static_cast<std::int32_t>(dst_w),
                static_cast<std::int32_t>(dst_h)};
    }
    const double src = static_cast<double>(src_w) / static_cast<double>(src_h);
    const double dst = static_cast<double>(dst_w) / static_cast<double>(dst_h);
    std::int32_t w = 0;
    std::int32_t h = 0;
    if (std::strcmp(mode, "fill") == 0) {  // recorta para llenar (sin bandas)
        if (dst > src) {
            w = static_cast<std::int32_t>(dst_w);
            h = static_cast<std::int32_t>(static_cast<double>(dst_w) / src + 0.5);
        } else {
            h = static_cast<std::int32_t>(dst_h);
            w = static_cast<std::int32_t>(static_cast<double>(dst_h) * src + 0.5);
        }
        return {(static_cast<std::int32_t>(dst_w) - w) / 2,
                (static_cast<std::int32_t>(dst_h) - h) / 2, w, h};
    }
    // "fit": 16:9 completa y centrada, con bandas negras.
    if (dst > src) {
        h = static_cast<std::int32_t>(dst_h);
        w = static_cast<std::int32_t>(static_cast<double>(dst_h) * src + 0.5);
    } else {
        w = static_cast<std::int32_t>(dst_w);
        h = static_cast<std::int32_t>(static_cast<double>(dst_w) / src + 0.5);
    }
    return {(static_cast<std::int32_t>(dst_w) - w) / 2,
            (static_cast<std::int32_t>(dst_h) - h) / 2, w, h};
}

}  // namespace pes6::ge

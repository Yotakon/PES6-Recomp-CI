// Prueba de la relacion de aspecto de la presentacion.
//
//   ge_aspect_test
//
// Comprueba que `fit_aspect` mantiene 480x272 (16:9) sin deformar, que `fill`
// llena la pantalla recortando y que `stretch` ocupa todo. No necesita Vulkan
// ni dispositivo: es una funcion pura.
#include <cstdio>

#include "ge/ge_aspect.hpp"

namespace {

int failures = 0;

void check(bool ok, const char *what) {
    std::printf("%s %s\n", ok ? "ok" : "FALLO", what);
    if (!ok) ++failures;
}

// 2400x1080 (20:9, movil tipico) con fuente 480x272 (16:9).
constexpr std::uint32_t kSrcW = 480, kSrcH = 272;
constexpr std::uint32_t kDstW = 2400, kDstH = 1080;

}  // namespace

int main() {
    using pes6::ge::fit_aspect;

    // fit: altura completa, ancho 16:9 y centrada -> bandas laterales.
    const auto fit = fit_aspect(kSrcW, kSrcH, kDstW, kDstH, "fit");
    check(fit.y == 0 && fit.h == static_cast<int>(kDstH), "fit usa toda la altura");
    check(fit.w == 1906, "fit conserva 16:9 (1906 px)");
    check(fit.x == (static_cast<int>(kDstW) - fit.w) / 2, "fit centrada en X");
    check(fit.x > 0, "fit deja bandas laterales en 20:9");
    {
        // 480x272 no es exactamente 16:9 sino 30:17 (1,7647).
        const double ratio = static_cast<double>(fit.w) / static_cast<double>(fit.h);
        check(ratio > 1.76 && ratio < 1.77, "fit mantiene la relacion 30:17");
    }

    // fill: ancho completo, recorte vertical simetrico.
    const auto fill = fit_aspect(kSrcW, kSrcH, kDstW, kDstH, "fill");
    check(fill.x == 0 && fill.w == static_cast<int>(kDstW), "fill usa todo el ancho");
    check(fill.h == 1360, "fill recorta a 1360 px de alto");
    check(fill.y == (static_cast<int>(kDstH) - fill.h) / 2, "fill recorta simetrico");

    // stretch: ocupa todo, sin bandas.
    const auto stretch = fit_aspect(kSrcW, kSrcH, kDstW, kDstH, "stretch");
    check(stretch.x == 0 && stretch.y == 0, "stretch empieza en el origen");
    check(stretch.w == static_cast<int>(kDstW) && stretch.h == static_cast<int>(kDstH),
          "stretch ocupa toda la pantalla");

    // Pantalla con la relacion exacta de la PSP (480x272 = 30:17): sin bandas.
    const auto exact = fit_aspect(kSrcW, kSrcH, 1920, 1088, "fit");
    check(exact.x == 0 && exact.y == 0 && exact.w == 1920 && exact.h == 1088,
          "fit sin bandas con relacion 30:17");

    // Entradas invalidas: rectangulo vacio (no debe romper la presentacion).
    const auto zero = fit_aspect(0, kSrcH, kDstW, kDstH, "fit");
    check(zero.w == 0 && zero.h == 0, "fuente nula devuelve rectangulo vacio");

    if (failures != 0) {
        std::printf("%d fallos\n", failures);
        return 1;
    }
    std::printf("ge_aspect_test OK\n");
    return 0;
}

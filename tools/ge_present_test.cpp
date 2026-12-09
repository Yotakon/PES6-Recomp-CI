// Prueba del Presenter: VRAM sintetica -> RGBA -> swapchain.
//
//   ge_present_test
//
// Pinta un framebuffer 512x272 en 5551 dentro de una VRAM simulada, lo presenta
// y comprueba que el RGBA resultante tiene los colores esperados. Tambien deja
// un PPM en el temporal para inspeccion visual.
#include <cstdio>
#include <cstdlib>
#include <vector>

#include "ge/ge_present.hpp"

namespace {

int failures = 0;

void check(bool ok, const char *what) {
    std::printf("%s %s\n", ok ? "ok" : "FALLO", what);
    if (!ok) ++failures;
}

std::uint16_t pack5551(std::uint32_t r, std::uint32_t g, std::uint32_t b,
                       bool opaque) {
    return static_cast<std::uint16_t>((opaque ? 0x8000u : 0u) | (r & 0x1F) |
                                      ((g & 0x1F) << 5) | ((b & 0x1F) << 10));
}

}  // namespace

int main() {
    // Visible 480x272 dentro de un buffer de stride 512 (como la PSP).
    constexpr std::uint32_t kWidth = 480, kHeight = 272, kStride = 512;
    std::vector<std::uint8_t> vram(2u * 1024u * 1024u, 0);
    const std::uint16_t red = pack5551(31, 0, 0, true);
    const std::uint16_t green = pack5551(0, 31, 0, true);
    for (std::uint32_t y = 0; y < kHeight; ++y) {
        for (std::uint32_t x = 0; x < kWidth; ++x) {
            std::uint16_t value = 0;
            if (x < kWidth / 2 && y < kHeight / 2) value = red;
            else if (x >= kWidth / 2 && y >= kHeight / 2) value = green;
            const std::size_t off = (static_cast<std::size_t>(y) * kStride + x) * 2u;
            vram[off] = static_cast<std::uint8_t>(value & 0xFF);
            vram[off + 1] = static_cast<std::uint8_t>(value >> 8);
        }
    }

    pes6::ge::Presenter presenter;
    if (!presenter.init(kWidth, kHeight)) {
        std::fprintf(stderr, "fallo init del Presenter\n");
        return 1;
    }
    presenter.set_framebuffer(0, kStride, 1);  // 5551
    if (!presenter.present(vram.data(), vram.size())) {
        std::fprintf(stderr, "fallo present\n");
        return 1;
    }
    const auto &rgba = presenter.last_rgba();
    auto pixel = [&](std::uint32_t x, std::uint32_t y, int channel) {
        return rgba[(static_cast<std::size_t>(y) * kWidth + x) * 4u + channel];
    };
    check(pixel(100, 50, 0) > 240 && pixel(100, 50, 1) < 16, "arriba-izquierda rojo");
    check(pixel(400, 200, 1) > 240 && pixel(400, 200, 0) < 16, "abajo-derecha verde");
    check(pixel(50, 200, 0) == 0 && pixel(50, 200, 1) == 0, "zona vacia negra");
    check(presenter.has_swapchain(), "swapchain headless disponible");

    const char *out = std::getenv("PES6_PRESENT_TEST_OUT");
    if (out != nullptr && *out != '\0') {
        check(presenter.save_ppm(out), "PPM guardado");
        std::printf("ppm -> %s\n", out);
    }

    std::printf("%s\n", failures == 0 ? "ge_present_test OK" : "ge_present_test con fallos");
    return failures == 0 ? 0 : 1;
}

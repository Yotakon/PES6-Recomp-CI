// Prueba del pipeline de rectangulos (color solido) del backend Vulkan.
//
//   ge_vk_rects [W H]
//
// Limpia a azul oscuro y dibuja tres rectangulos con colores conocidos; despues
// lee los pixeles y comprueba que cada zona tiene su color exacto. Salida 0 si
// todo cuadra.
#include <cstdio>
#include <cstdlib>
#include <vector>

#include "ge/ge_vulkan.hpp"

namespace {

int failures = 0;

void check(bool ok, const char *what) {
    std::printf("%s %s\n", ok ? "ok" : "FALLO", what);
    if (!ok) ++failures;
}

std::uint32_t pixel(const std::vector<std::uint8_t> &rgba, std::uint32_t width,
                    std::uint32_t x, std::uint32_t y) {
    const std::size_t off = (static_cast<std::size_t>(y) * width + x) * 4u;
    return (static_cast<std::uint32_t>(rgba[off]) << 24) |
           (static_cast<std::uint32_t>(rgba[off + 1]) << 16) |
           (static_cast<std::uint32_t>(rgba[off + 2]) << 8) |
           static_cast<std::uint32_t>(rgba[off + 3]);
}

}  // namespace

int main(int argc, char **argv) {
    const auto width = argc > 1 ? static_cast<std::uint32_t>(std::strtoul(argv[1], nullptr, 0)) : 480u;
    const auto height = argc > 2 ? static_cast<std::uint32_t>(std::strtoul(argv[2], nullptr, 0)) : 272u;

    pes6::ge::VulkanOffscreen vk(width, height);
    if (!vk.valid()) {
        std::fprintf(stderr, "Vulkan: %s\n", vk.error().c_str());
        return 1;
    }
    const std::uint32_t background = 0x102030FFu;
    const std::uint32_t red = 0xFF0000FFu;
    const std::uint32_t green = 0x00FF00FFu;
    const std::uint32_t blue = 0x0000FFFFu;
    std::vector<pes6::ge::VulkanOffscreen::Rect> rects = {
        {10.0f, 10.0f, 40.0f, 30.0f, red},
        {100.0f, 50.0f, 60.0f, 40.0f, green},
        {200.0f, 100.0f, 50.0f, 50.0f, blue},
    };
    if (!vk.draw_rects(rects, background)) {
        std::fprintf(stderr, "fallo draw_rects\n");
        return 1;
    }
    std::vector<std::uint8_t> frame;
    if (!vk.read_pixels(frame) || frame.size() != width * height * 4u) {
        std::fprintf(stderr, "fallo read_pixels\n");
        return 1;
    }
    check(pixel(frame, width, 20, 20) == red, "rect rojo");
    check(pixel(frame, width, 120, 60) == green, "rect verde");
    check(pixel(frame, width, 220, 120) == blue, "rect azul");
    check(pixel(frame, width, 5, 5) == background, "fondo fuera de rects");
    check(pixel(frame, width, 300, 200) == background, "fondo abajo");

    std::printf("%s\n", failures == 0 ? "ge_vk_rects OK" : "ge_vk_rects con fallos");
    return failures == 0 ? 0 : 1;
}

// Prueba de presentacion con swapchain headless (sin ventana).
//
//   ge_vk_present [W H] [--frames N]
//
// Crea el backend con swapchain headless, dibuja un patron de rectangulos y
// presenta N frames. Comprueba que se pudo presentar al menos una vez.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "ge/ge_vulkan.hpp"

int main(int argc, char **argv) {
    std::uint32_t width = 512, height = 272;
    int frames = 3;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--frames") == 0 && i + 1 < argc) {
            frames = std::atoi(argv[++i]);
        } else if (argv[i][0] != '-') {
            width = static_cast<std::uint32_t>(std::strtoul(argv[i], nullptr, 0));
            if (i + 1 < argc) height = static_cast<std::uint32_t>(std::strtoul(argv[++i], nullptr, 0));
        }
    }

    pes6::ge::VulkanOffscreen vk(width, height, true);
    if (!vk.valid()) {
        std::fprintf(stderr, "Vulkan: %s\n", vk.error().c_str());
        return 1;
    }
    if (!vk.has_swapchain()) {
        std::fprintf(stderr, "sin swapchain headless (VK_EXT_headless_surface)\n");
        return 1;
    }
    std::vector<pes6::ge::VulkanOffscreen::Rect> rects = {
        {0.0f, 0.0f, 256.0f, 136.0f, 0x204080FFu},
        {256.0f, 0.0f, 256.0f, 136.0f, 0x408020FFu},
        {0.0f, 136.0f, 512.0f, 136.0f, 0x802040FFu},
    };
    int presented = 0;
    for (int i = 0; i < frames; ++i) {
        if (!vk.draw_rects(rects, 0x101010FFu)) {
            std::fprintf(stderr, "fallo draw_rects en frame %d\n", i);
            return 1;
        }
        if (vk.present()) {
            ++presented;
        } else {
            std::fprintf(stderr, "fallo present en frame %d\n", i);
            return 1;
        }
    }
    std::printf("ge_vk_present OK %ux%u swapchain=si frames=%d\n", width, height,
                presented);
    return 0;
}

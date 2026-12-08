// Backend Vulkan offscreen del GE (fase G1).
//
// En Termux no hay swapchain (no hay ventana): se renderiza a una imagen, se
// copia a un buffer y se devuelve en RGBA para volcarla a fichero. La swapchain
// se anadira en el APK sobre la misma clase sin cambiar el pipeline.
//
// Uso previsto:
//   VulkanOffscreen vk(512, 272);
//   TextureId t = vk.upload_rgba(pixels, w, h);
//   vk.draw_textured(t);            // quad a pantalla completa
//   vk.read_pixels(out);            // RGBA del framebuffer
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace pes6::ge {

class VulkanOffscreen {
public:
    // `present=true` crea una swapchain headless (VK_EXT_headless_surface) para
    // presentar de verdad sin ventana; si no esta disponible se queda offscreen.
    //
    // `native_window` es el ANativeWindow* del host Android (APK SDL3). Si no es
    // cero se crea VK_KHR_android_surface sobre esa ventana y se presenta en
    // ella; el fallback headless sigue disponible cuando vale 0.
    VulkanOffscreen(std::uint32_t width, std::uint32_t height,
                    bool present = false,
                    std::uintptr_t native_window = 0);
    ~VulkanOffscreen();
    VulkanOffscreen(const VulkanOffscreen &) = delete;
    VulkanOffscreen &operator=(const VulkanOffscreen &) = delete;

    [[nodiscard]] bool valid() const { return ok_; }
    [[nodiscard]] const std::string &error() const { return error_; }
    [[nodiscard]] std::uint32_t width() const { return width_; }
    [[nodiscard]] std::uint32_t height() const { return height_; }

    // Sube una textura RGBA8 (filas de arriba abajo) y la deja como unica
    // textura seleccionable.
    bool upload_rgba(const std::uint8_t *pixels, std::uint32_t w, std::uint32_t h);

    struct Rect {
        float x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f;  // pixeles, origen arriba-izq
        std::uint32_t rgba = 0xFFFFFFFFu;
    };

    // Dibuja un quad a pantalla completa con la textura enlazada.
    bool draw_textured();

    // Limpia a `clear_rgba` y dibuja rectangulos opacos (color solido).
    bool draw_rects(const std::vector<Rect> &rects, std::uint32_t clear_rgba);

    // Limpia el framebuffer a `rgba` (0xRRGGBBAA) y lo presenta.
    bool clear(std::uint32_t rgba);

    // Lee el framebuffer actual a `out` (width*height*4 bytes, RGBA8).
    bool read_pixels(std::vector<std::uint8_t> &out);

    // Handles de bajo nivel para backends que dibujan en el mismo dispositivo
    // (ge_gpu_vk.cpp). Son punteros opacos de Vulkan.
    struct CoreHandles {
        void *instance = nullptr;
        void *gpu = nullptr;
        void *device = nullptr;
        void *queue = nullptr;
        std::uint64_t pool = 0;  // VkCommandPool
        std::uint32_t queue_family = 0;
        std::uint32_t color_format = 0;  // VkFormat de la swapchain
    };
    [[nodiscard]] CoreHandles core_handles() const;

    // Presenta una imagen externa (VkImage) que esta en
    // COLOR_ATTACHMENT_OPTIMAL: se recortan las primeras `src_w` x `src_h`
    // columnas/filas y se estiran a toda la swapchain. La deja en el mismo layout.
    bool present_image(std::uint64_t vk_image, std::uint32_t src_w, std::uint32_t src_h);

    // Copia el framebuffer al swapchain headless y lo presenta.
    [[nodiscard]] bool has_swapchain() const;
    bool present();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    std::uint32_t width_ = 0;
    std::uint32_t height_ = 0;
    bool ok_ = false;
    std::string error_;
};

}  // namespace pes6::ge

// Presentacion del framebuffer del juego con el backend Vulkan.
//
// `sceDisplaySetFrameBuf` deja direccion, stride y formato; el bucle del host
// llama a `present()` con la VRAM del guest. Se convierte (565/5551/4444/8888)
// a RGBA8, se sube al backend y se presenta por la swapchain headless. Si no
// hay swapchain, el frame queda en memoria para volcarlo a PPM.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "ge/ge_gpu_vk.hpp"
#include "ge/ge_vulkan.hpp"

namespace pes6::ge {

class Presenter {
public:
    Presenter() = default;
    ~Presenter();

    // `native_window` != 0 presenta en esa ANativeWindow (APK Android); con 0
    // se usa la swapchain headless de siempre.
    bool init(std::uint32_t width = 512, std::uint32_t height = 272,
              std::uintptr_t native_window = 0);

    // Datos de sceDisplaySetFrameBuf (formato 0=565, 1=5551, 2=4444, 3=8888).
    void set_framebuffer(std::uint32_t address, std::uint32_t stride,
                         std::uint32_t format);
    [[nodiscard]] bool enabled() const { return enabled_; }
    [[nodiscard]] bool has_swapchain() const {
        return vk_ != nullptr && vk_->has_swapchain();
    }
    [[nodiscard]] const std::string &error() const { return error_; }
    [[nodiscard]] bool gpu_enabled() const { return gpu_ != nullptr; }

    // Convierte `vram` (base del guest) y presenta un frame.
    bool present(const std::uint8_t *vram, std::size_t vram_size);

    [[nodiscard]] const std::vector<std::uint8_t> &last_rgba() const { return rgba_; }
    bool save_ppm(const std::string &path) const;
    [[nodiscard]] std::uint32_t width() const { return width_; }
    [[nodiscard]] std::uint32_t height() const { return height_; }

private:
    std::unique_ptr<VulkanOffscreen> vk_;
    std::unique_ptr<GpuRenderer> gpu_;  // se destruye antes que vk_
    std::uint32_t width_ = 0;
    std::uint32_t height_ = 0;
    std::uint32_t address_ = 0;
    std::uint32_t stride_ = 0;
    std::uint32_t format_ = 0;
    bool enabled_ = false;
    std::vector<std::uint8_t> rgba_;
    std::string error_;
};

// Estado global que rellena el HLE de sceDisplay (host/main lo usa).
void pes6_ge_set_framebuffer(std::uint32_t address, std::uint32_t stride,
                             std::uint32_t format);
[[nodiscard]] bool pes6_ge_framebuffer_ready();
void pes6_ge_get_framebuffer(std::uint32_t &address, std::uint32_t &stride,
                             std::uint32_t &format);

}  // namespace pes6::ge

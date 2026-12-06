#include "ge/ge_present.hpp"

#include <cstdio>

#include "ge/ge_formats.hpp"

namespace pes6::ge {
namespace {

std::uint32_t g_fb_address = 0;
std::uint32_t g_fb_stride = 0;
std::uint32_t g_fb_format = 0;
bool g_fb_ready = false;

}  // namespace

void pes6_ge_set_framebuffer(std::uint32_t address, std::uint32_t stride,
                             std::uint32_t format) {
    g_fb_address = address;
    g_fb_stride = stride;
    g_fb_format = format;
    g_fb_ready = stride != 0;
}

bool pes6_ge_framebuffer_ready() { return g_fb_ready; }

void pes6_ge_get_framebuffer(std::uint32_t &address, std::uint32_t &stride,
                             std::uint32_t &format) {
    address = g_fb_address;
    stride = g_fb_stride;
    format = g_fb_format;
}

bool Presenter::init(std::uint32_t width, std::uint32_t height,
                     std::uintptr_t native_window) {
    width_ = width;
    height_ = height;
    vk_ = std::make_unique<VulkanOffscreen>(width, height, /*present=*/true,
                                           native_window);
    rgba_.assign(static_cast<std::size_t>(width) * height * 4u, 0);
    if (!vk_->valid()) {
        error_ = vk_->error();
        return false;
    }
    return true;
}

void Presenter::set_framebuffer(std::uint32_t address, std::uint32_t stride,
                                std::uint32_t format) {
    address_ = address;
    stride_ = stride;
    format_ = format;
    enabled_ = stride != 0;
}

bool Presenter::present(const std::uint8_t *vram, std::size_t vram_size) {
    if (!enabled_ || vram == nullptr) return false;
    const PixelFormat format = format_ == 0 ? PixelFormat::Psm5650
        : format_ == 1 ? PixelFormat::Psm5551
        : format_ == 2 ? PixelFormat::Psm4444
        : PixelFormat::Psm8888;
    const std::size_t bpp = format == PixelFormat::Psm8888 ? 4u : 2u;
    if (address_ + static_cast<std::size_t>(height_ - 1) * stride_ * bpp +
            static_cast<std::size_t>(width_) * bpp > vram_size) {
        return false;
    }
    for (std::uint32_t y = 0; y < height_; ++y) {
        const std::uint8_t *row = vram + address_ +
            static_cast<std::size_t>(y) * stride_ * bpp;
        for (std::uint32_t x = 0; x < width_; ++x) {
            std::uint8_t px[4]{};
            if (bpp == 2u) {
                const auto value = static_cast<std::uint16_t>(row[x * 2] |
                    (static_cast<std::uint16_t>(row[x * 2 + 1]) << 8));
                decode_ge16(value, format, px);
            } else {
                const auto value = static_cast<std::uint32_t>(row[x * 4] |
                    (static_cast<std::uint32_t>(row[x * 4 + 1]) << 8) |
                    (static_cast<std::uint32_t>(row[x * 4 + 2]) << 16) |
                    (static_cast<std::uint32_t>(row[x * 4 + 3]) << 24));
                decode_ge32(value, px);
            }
            const std::size_t dst = (static_cast<std::size_t>(y) * width_ + x) * 4u;
            rgba_[dst + 0] = px[0];
            rgba_[dst + 1] = px[1];
            rgba_[dst + 2] = px[2];
            rgba_[dst + 3] = px[3];
        }
    }
    if (!vk_->upload_rgba(rgba_.data(), width_, height_)) return false;
    if (!vk_->draw_textured()) return false;
    return vk_->present();
}

bool Presenter::save_ppm(const std::string &path) const {
    if (rgba_.empty()) return false;
    FILE *f = std::fopen(path.c_str(), "wb");
    if (f == nullptr) return false;
    std::fprintf(f, "P6\n%u %u\n255\n", width_, height_);
    for (std::uint32_t y = 0; y < height_; ++y) {
        for (std::uint32_t x = 0; x < width_; ++x) {
            const std::size_t src = (static_cast<std::size_t>(y) * width_ + x) * 4u;
            std::fwrite(rgba_.data() + src, 1, 3, f);
        }
    }
    std::fclose(f);
    return true;
}

}  // namespace pes6::ge

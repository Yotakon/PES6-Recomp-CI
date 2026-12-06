// Prueba de ida y vuelta del backend Vulkan offscreen.
//
//   ge_vk_smoke IN.rgba W H OUT.rgba [--clear RRGGBBAA]
//
// Con IN/OUT en RGBA8 (filas de arriba abajo). Sube IN como textura, la dibuja
// a pantalla completa, lee el framebuffer y lo deja en OUT. Si la ruta Vulkan es
// correcta, OUT debe ser identico a IN (lo comprueba tools/vk_roundtrip.py con
// diff_frames.py). Con --clear solo limpia a ese color y vuelca.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "ge/ge_vulkan.hpp"

namespace {

bool read_file(const char *path, std::vector<std::uint8_t> &out) {
    FILE *f = std::fopen(path, "rb");
    if (f == nullptr) return false;
    std::fseek(f, 0, SEEK_END);
    const long size = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (size < 0) {
        std::fclose(f);
        return false;
    }
    out.resize(static_cast<std::size_t>(size));
    const std::size_t got = std::fread(out.data(), 1, out.size(), f);
    std::fclose(f);
    return got == out.size();
}

bool write_file(const char *path, const std::vector<std::uint8_t> &data) {
    FILE *f = std::fopen(path, "wb");
    if (f == nullptr) return false;
    const std::size_t put = std::fwrite(data.data(), 1, data.size(), f);
    std::fclose(f);
    return put == data.size();
}

}  // namespace

int main(int argc, char **argv) {
    if (argc < 5) {
        std::fprintf(stderr,
                     "uso: ge_vk_smoke IN.rgba W H OUT.rgba [--clear RRGGBBAA]\n");
        return 2;
    }
    const char *in_path = argv[1];
    const auto width = static_cast<std::uint32_t>(std::strtoul(argv[2], nullptr, 0));
    const auto height = static_cast<std::uint32_t>(std::strtoul(argv[3], nullptr, 0));
    const char *out_path = argv[4];
    std::uint32_t clear_color = 0;
    bool do_clear = false;
    if (argc >= 7 && std::strcmp(argv[5], "--clear") == 0) {
        clear_color = static_cast<std::uint32_t>(std::strtoul(argv[6], nullptr, 16));
        do_clear = true;
    }

    std::vector<std::uint8_t> input;
    if (!read_file(in_path, input)) {
        std::fprintf(stderr, "no puedo leer %s\n", in_path);
        return 1;
    }
    const std::size_t expected = static_cast<std::size_t>(width) * height * 4u;
    if (input.size() < expected) {
        std::fprintf(stderr, "entrada corta: %zu < %zu bytes\n", input.size(), expected);
        return 1;
    }

    pes6::ge::VulkanOffscreen vk(width, height);
    if (!vk.valid()) {
        std::fprintf(stderr, "Vulkan: %s\n", vk.error().c_str());
        return 1;
    }
    if (do_clear) {
        if (!vk.clear(clear_color)) {
            std::fprintf(stderr, "fallo clear\n");
            return 1;
        }
    } else {
        if (!vk.upload_rgba(input.data(), width, height)) {
            std::fprintf(stderr, "fallo upload_rgba\n");
            return 1;
        }
        if (!vk.draw_textured()) {
            std::fprintf(stderr, "fallo draw_textured\n");
            return 1;
        }
    }
    std::vector<std::uint8_t> output;
    if (!vk.read_pixels(output)) {
        std::fprintf(stderr, "fallo read_pixels\n");
        return 1;
    }
    if (!write_file(out_path, output)) {
        std::fprintf(stderr, "no puedo escribir %s\n", out_path);
        return 1;
    }
    std::printf("ge_vk_smoke OK %ux%u -> %s (%zu bytes)\n", width, height, out_path,
                output.size());
    return 0;
}

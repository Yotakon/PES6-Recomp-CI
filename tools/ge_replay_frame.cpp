// Reproduce un frame capturado del oraculo con nuestro raster/backend.
//
//   ge_replay_frame DIR [--out frame.ppm] [--cpu] [--fb 0x44000]
//                      [--stride 512] [--format 1]
//
// DIR debe contener ram.bin (0x08800000, 2 MB), vram.bin (0x04000000, 2 MB) y
// lists.txt con las direcciones de sceGeListEnQueue en orden. Aplica cada lista
// con el estado persistente y rasteriza sobre la VRAM; al final vuelca el
// framebuffer visible a PPM (512x272) para compararlo con el oraculo.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "ge/ge_decode.hpp"
#include "ge/ge_formats.hpp"
#include "ge/ge_list.hpp"
#include "ge/ge_raster.hpp"
#include "ge/ge_state.hpp"

#ifdef PES6_HAVE_VULKAN
#include "ge/ge_gpu_vk.hpp"
#include "ge/ge_vulkan.hpp"
#endif

namespace {

constexpr std::uint32_t kRamBase = 0x08800000u;
constexpr std::uint32_t kVramBase = 0x04000000u;
constexpr std::uint32_t kWidth = 512u;
constexpr std::uint32_t kHeight = 272u;

std::vector<std::uint8_t> g_ram;
std::vector<std::uint8_t> g_vram;

const std::uint8_t *reader(void *, std::uint32_t address, std::size_t length) {
    const std::uint32_t canon = address & 0x1FFFFFFFu;
    if (canon >= kRamBase && canon + length <= kRamBase + g_ram.size()) {
        return g_ram.data() + (canon - kRamBase);
    }
    if (canon >= kVramBase && canon + length <= kVramBase + g_vram.size()) {
        return g_vram.data() + (canon - kVramBase);
    }
    return nullptr;
}

bool load(const std::string &path, std::vector<std::uint8_t> &out) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return !out.empty();
}

// Longitud de una lista: hasta el terminador o 64 KB.
std::size_t list_length(const std::uint8_t *data, std::size_t limit) {
    for (std::size_t i = 0; i + 4 <= limit; i += 4) {
        std::uint32_t word = 0;
        std::memcpy(&word, data + i, 4);
        const std::uint8_t opcode = static_cast<std::uint8_t>(word >> 24);
        if (opcode == 0x0Cu || opcode == 0x0Du) return i + 4;
    }
    return limit;
}

void write_ppm(const std::string &path, std::uint32_t fb_offset, std::uint32_t stride,
               std::uint32_t format) {
    FILE *f = std::fopen(path.c_str(), "wb");
    if (f == nullptr) return;
    std::fprintf(f, "P6\n%u %u\n255\n", kWidth, kHeight);
    const unsigned bpp = format == 3u ? 4u : 2u;
    for (std::uint32_t y = 0; y < kHeight; ++y) {
        for (std::uint32_t x = 0; x < kWidth; ++x) {
            const std::size_t at = fb_offset + (static_cast<std::size_t>(y) * stride + x) * bpp;
            std::uint8_t rgba[4]{};
            if (at + bpp <= g_vram.size()) {
                if (bpp == 2u) {
                    const auto v = static_cast<std::uint16_t>(g_vram[at] |
                        (static_cast<std::uint16_t>(g_vram[at + 1]) << 8));
                    pes6::ge::decode_ge16(v, static_cast<pes6::ge::PixelFormat>(format & 3u), rgba);
                } else {
                    const auto v = static_cast<std::uint32_t>(g_vram[at] |
                        (static_cast<std::uint32_t>(g_vram[at + 1]) << 8) |
                        (static_cast<std::uint32_t>(g_vram[at + 2]) << 16) |
                        (static_cast<std::uint32_t>(g_vram[at + 3]) << 24));
                    pes6::ge::decode_ge32(v, rgba);
                }
            }
            std::fwrite(rgba, 1, 3, f);
        }
    }
    std::fclose(f);
}

}  // namespace

int main(int argc, char **argv) {
    if (argc < 2) {
        std::fprintf(stderr,
                     "uso: ge_replay_frame DIR [--out frame.ppm] [--fb 0x44000] "
                     "[--stride 512] [--format 1]\n");
        return 2;
    }
    const std::string dir = argv[1];
    std::string out = dir + "/frame.ppm";
    std::uint32_t fb_offset = 0x44000u, stride = 512u, format = 1u;
    bool use_gpu = false;
    bool use_gpu_last = false;
    std::string state_file, draw_file;
    long tail_draw = -1;  // aplicar estado a todo, rasterizar solo las ultimas N
    for (int i = 2; i < argc; ++i) {
        if (std::strcmp(argv[i], "--gpu") == 0) use_gpu = true;
        else if (std::strcmp(argv[i], "--tail") == 0 && i + 1 < argc)
            tail_draw = std::atol(argv[++i]);
        else if (std::strcmp(argv[i], "--state-file") == 0 && i + 1 < argc)
            state_file = argv[++i];
        else if (std::strcmp(argv[i], "--draw-file") == 0 && i + 1 < argc)
            draw_file = argv[++i];
        else if (std::strcmp(argv[i], "--gpu-last") == 0) use_gpu_last = true;
        else
        if (std::strcmp(argv[i], "--out") == 0 && i + 1 < argc) out = argv[++i];
        else if (std::strcmp(argv[i], "--fb") == 0 && i + 1 < argc)
            fb_offset = static_cast<std::uint32_t>(std::strtoul(argv[++i], nullptr, 0));
        else if (std::strcmp(argv[i], "--stride") == 0 && i + 1 < argc)
            stride = static_cast<std::uint32_t>(std::strtoul(argv[++i], nullptr, 0));
        else if (std::strcmp(argv[i], "--format") == 0 && i + 1 < argc)
            format = static_cast<std::uint32_t>(std::strtoul(argv[++i], nullptr, 0));
    }
    if (!load(dir + "/ram.bin", g_ram) || !load(dir + "/vram.bin", g_vram)) {
        std::fprintf(stderr, "faltan ram.bin o vram.bin en %s\n", dir.c_str());
        return 1;
    }
    std::ifstream lists(dir + "/lists.txt");
    if (!lists) {
        std::fprintf(stderr, "falta lists.txt en %s\n", dir.c_str());
        return 1;
    }
    pes6::ge::ge_raster_set_memory_reader(&reader, nullptr);

#ifdef PES6_HAVE_VULKAN
    std::unique_ptr<pes6::ge::VulkanOffscreen> vk;
    std::unique_ptr<pes6::ge::GpuRenderer> gpu;
    if (use_gpu) {
        vk = std::make_unique<pes6::ge::VulkanOffscreen>(kWidth, kHeight, false);
        if (!vk->valid()) {
            std::fprintf(stderr, "Vulkan: %s\n", vk->error().c_str());
            return 1;
        }
        std::string error;
        gpu = pes6::ge::GpuRenderer::create(*vk, 1, error);
        if (gpu == nullptr) {
            std::fprintf(stderr, "GpuRenderer: %s\n", error.c_str());
            return 1;
        }
        pes6::ge::ge_raster_set_gpu(gpu.get());
    }
#else
    if (use_gpu) {
        std::fprintf(stderr, "compilado sin Vulkan: usa la ruta CPU\n");
        return 1;
    }
#endif

    pes6::ge::GeState state{};
    pes6::ge::ge_state_reset(state);
    // El estado del GE es persistente y el juego fija escala/offset de UV en el
    // arranque; al reproducir desde una ventana suelta hay que partir de los
    // valores por defecto del hardware (escala 1.0, offset 0).
    state.regs[0x48] = 0x3F8000u;
    state.regs[0x49] = 0x3F8000u;
    state.regs[0x4A] = 0;
    state.regs[0x4B] = 0;

    auto read_list_file = [](const std::string &path) {
        std::vector<std::string> out;
        if (path.empty()) return out;
        std::ifstream in(path);
        for (std::string l; std::getline(in, l);) {
            while (!l.empty() && (l.back() == '\r' || l.back() == ' ')) l.pop_back();
            if (!l.empty()) out.push_back(l);
        }
        return out;
    };
    // Estado: aplicar comandos de todas las listas indicadas, sin rasterizar.
    for (const auto &entry : read_list_file(state_file.empty() ? (dir + "/lists.txt")
                                                               : state_file)) {
        const std::uint32_t address = static_cast<std::uint32_t>(
            std::strtoul(entry.c_str(), nullptr, 16));
        const std::uint8_t *data = reader(nullptr, address, 0x10000u);
        std::size_t limit = 0x10000u;
        if (data == nullptr) {
            for (limit = 0x1000u; limit >= 4u; limit /= 2u) {
                data = reader(nullptr, address, limit);
                if (data != nullptr) break;
            }
        }
        if (data == nullptr) continue;
        const auto decoded = pes6::ge::decode(data, list_length(data, limit));
        pes6::ge::ge_state_apply_list(state, decoded);
    }

    std::vector<std::string> queue = draw_file.empty()
        ? read_list_file(dir + "/lists.txt") : read_list_file(draw_file);
    std::size_t applied = 0, rasterized = 0, index = 0;
    for (const std::string &entry : queue) {
        std::string line = entry;
        const std::uint32_t address = static_cast<std::uint32_t>(std::strtoul(line.c_str(), nullptr, 16));
        const std::uint8_t *data = reader(nullptr, address, 0x10000u);
        std::size_t limit = 0x10000u;
        if (data == nullptr) {
            // Puede ser una lista pequena cerca del final de la region.
            for (limit = 0x1000u; limit >= 4u; limit /= 2u) {
                data = reader(nullptr, address, limit);
                if (data != nullptr) break;
            }
        }
        if (data == nullptr) continue;
        const std::size_t length = list_length(data, limit);
        const auto decoded = pes6::ge::decode(data, length);
        pes6::ge::ge_state_apply_list(state, decoded);
        const bool raster_this = tail_draw < 0 ||
            index + static_cast<std::size_t>(tail_draw) >= queue.size();
        if (raster_this) {
            pes6::ge::ge_raster_list(state, data, length, fb_offset, stride, format,
                                     g_vram.data(), g_vram.size());
            rasterized += pes6::ge::ge_raster_last_stats().primitives;
        }
        ++applied;
        ++index;
    }
    const auto &stats = pes6::ge::ge_raster_last_stats();
#ifdef PES6_HAVE_VULKAN
    if (gpu != nullptr) {
        if (const char *h = std::getenv("PES6_GPU_TEXQUAD")) {
            pes6::ge::GpuDrawState st{};
            st.texture = static_cast<std::uint32_t>(std::strtoul(h, nullptr, 0));
            st.tex_func = 3;   // replace
            st.blend = false;
            st.alpha_test = false;
            const pes6::ge::GpuVertex quad[6] = {
                {0.0f, 0.0f, 0.0f, 0.0f, 0xFFFFFFFFu},
                {512.0f, 0.0f, 1.0f, 0.0f, 0xFFFFFFFFu},
                {512.0f, 272.0f, 1.0f, 1.0f, 0xFFFFFFFFu},
                {0.0f, 0.0f, 0.0f, 0.0f, 0xFFFFFFFFu},
                {512.0f, 272.0f, 1.0f, 1.0f, 0xFFFFFFFFu},
                {0.0f, 272.0f, 0.0f, 1.0f, 0xFFFFFFFFu}};
            gpu->draw_triangles(st, quad, 6u);
        }
    }
    if (gpu != nullptr) {
        if (const char *h = std::getenv("PES6_GPU_DUMPTEX")) {
            const std::uint32_t handle = static_cast<std::uint32_t>(
                std::strtoul(h, nullptr, 0));
            std::vector<std::uint8_t> rgba;
            if (gpu->read_texture(handle, rgba) && rgba.size() == 128u * 128u * 4u) {
                const std::string path = dir + "/gpu_tex_" + std::to_string(handle) + ".ppm";
                FILE *f = std::fopen(path.c_str(), "wb");
                if (f) {
                    std::fprintf(f, "P6\n128 128\n255\n");
                    for (std::size_t i = 0; i + 3 < rgba.size(); i += 4)
                        std::fwrite(rgba.data() + i, 1, 3, f);
                    std::fclose(f);
                    std::printf("textura %u -> %s\n", handle, path.c_str());
                }
            }
        }
    }
    if (gpu != nullptr && std::getenv("PES6_GPU_TESTTRI") != nullptr) {
        pes6::ge::GpuDrawState st{};
        st.texture = 0;
        const pes6::ge::GpuVertex tri[3] = {
            {0.0f, 0.0f, 0.0f, 0.0f, 0xFFFFFFFFu},
            {480.0f, 0.0f, 0.0f, 0.0f, 0xFF00FFFFu},
            {0.0f, 272.0f, 0.0f, 0.0f, 0xFFFF00FFu}};
        gpu->draw_triangles(st, tri, 3u);
    }
#endif
#ifdef PES6_HAVE_VULKAN
    if (gpu != nullptr) {
        std::vector<std::uint8_t> rgba;
        const bool read_ok = use_gpu_last ? gpu->read_current(rgba)
                                          : gpu->read_target(fb_offset, rgba);
        if (!read_ok) {
            std::fprintf(stderr, "no se pudo leer el target GPU 0x%X\n", fb_offset);
            return 1;
        }
        FILE *f = std::fopen(out.c_str(), "wb");
        if (f == nullptr) return 1;
        std::fprintf(f, "P6\n%u %u\n255\n", kWidth, kHeight);
        for (std::uint32_t y = 0; y < kHeight; ++y) {
            for (std::uint32_t x = 0; x < kWidth; ++x) {
                const std::size_t at = (static_cast<std::size_t>(y) * kWidth + x) * 4u;
                std::fwrite(rgba.data() + at, 1, 3, f);
            }
        }
        std::fclose(f);
        pes6::ge::ge_raster_set_gpu(nullptr);
        std::printf("(gpu) ");
    } else
#endif
    {
        write_ppm(out, fb_offset, stride, format);
    }
    std::printf("%s: %zu listas aplicadas, %zu prims, ultimo stats tris=%u pixels=%llu -> %s\n",
                dir.c_str(), applied, rasterized, stats.triangles,
                static_cast<unsigned long long>(stats.pixels), out.c_str());
    return 0;
}

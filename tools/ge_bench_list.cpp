// Banco de pruebas del coste de render con una lista real del juego.
//
//   ge_bench_list LISTA.bin [FRAMES] [--cpu] [--width W --height H]
//
// Coloca el volcado en 0x089D78C0 (donde el juego tiene la lista del menu),
// aplica su estado y rasteriza N frames sobre una VRAM sintetica. Con GPU,
// mide tambien el present. Sirve para cuantificar el coste por frame sin
// depender de que el arranque llegue a sceDisplaySetFrameBuf.
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "ge/ge_decode.hpp"
#include "ge/ge_gpu_vk.hpp"
#include "ge/ge_list.hpp"
#include "ge/ge_raster.hpp"
#include "ge/ge_state.hpp"
#include "ge/ge_vulkan.hpp"

namespace {

constexpr std::uint32_t kRamBase = 0x08800000u;
constexpr std::uint32_t kRamSize = 32u * 1024u * 1024u;
constexpr std::uint32_t kVramBase = 0x04000000u;
constexpr std::uint32_t kVramSize = 2u * 1024u * 1024u;
constexpr std::uint32_t kListAddress = 0x089D78C0u;

std::vector<std::uint8_t> g_ram;
std::vector<std::uint8_t> g_vram;

const std::uint8_t *reader(void *, std::uint32_t address, std::size_t length) {
    const std::uint32_t canon = address & 0x1FFFFFFFu;
    if (canon >= kRamBase && canon + length <= kRamBase + kRamSize) {
        return g_ram.data() + (canon - kRamBase);
    }
    if (canon >= kVramBase && canon + length <= kVramBase + kVramSize) {
        return g_vram.data() + (canon - kVramBase);
    }
    return nullptr;
}

bool read_file(const char *path, std::vector<std::uint8_t> &out) {
    FILE *f = std::fopen(path, "rb");
    if (f == nullptr) return false;
    std::fseek(f, 0, SEEK_END);
    const long size = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    out.resize(static_cast<std::size_t>(size));
    const std::size_t got = std::fread(out.data(), 1, out.size(), f);
    std::fclose(f);
    return got == out.size();
}

double ms_since(std::chrono::steady_clock::time_point t0) {
    return std::chrono::duration<double, std::milli>(
               std::chrono::steady_clock::now() - t0).count();
}

}  // namespace

int main(int argc, char **argv) {
    if (argc < 2) {
        std::fprintf(stderr, "uso: ge_bench_list LISTA.bin [FRAMES] [--cpu]\n");
        return 2;
    }
    const char *list_path = argv[1];
    int frames = 60;
    bool cpu = false;
    bool opaque = false;
    std::uint32_t width = 512, height = 272;
    for (int i = 2; i < argc; ++i) {
        if (std::strcmp(argv[i], "--cpu") == 0) cpu = true;
        else if (std::strcmp(argv[i], "--opaque") == 0) opaque = true;
        else if (std::strcmp(argv[i], "--width") == 0 && i + 1 < argc)
            width = static_cast<std::uint32_t>(std::strtoul(argv[++i], nullptr, 0));
        else if (std::strcmp(argv[i], "--height") == 0 && i + 1 < argc)
            height = static_cast<std::uint32_t>(std::strtoul(argv[++i], nullptr, 0));
        else frames = std::atoi(argv[i]);
    }
    if (frames <= 0) frames = 60;

    std::vector<std::uint8_t> blob;
    if (!read_file(list_path, blob) || blob.size() < 16u) {
        std::fprintf(stderr, "no puedo leer %s\n", list_path);
        return 1;
    }
    g_ram.assign(kRamSize, 0u);
    g_vram.assign(kVramSize, 0u);
    const std::size_t offset = kListAddress - kRamBase;
    if (offset + blob.size() > g_ram.size()) {
        std::fprintf(stderr, "lista demasiado grande\n");
        return 1;
    }
    std::memcpy(g_ram.data() + offset, blob.data(), blob.size());
    // La lista real trae colores con alfa 0 (el juego los modula en otra parte);
    // para medir rasterizado de verdad se pueden forzar vertices opacos.
    if (opaque) {
        constexpr std::size_t kVertexOffset = 8u;   // 0x089D78C8 - 0x089D78C0
        constexpr std::size_t kStride = 12u;
        for (std::size_t v = 0; v + kStride <= blob.size() - kVertexOffset; v += kStride) {
            std::uint8_t *px = g_ram.data() + offset + kVertexOffset + v;
            px[0] = px[1] = px[2] = px[3] = 0xFFu;
        }
    }

    pes6::ge::ge_raster_set_memory_reader(&reader, nullptr);

    pes6::ge::GeState state{};
    pes6::ge::ge_state_reset(state);
    const auto decoded = pes6::ge::decode(blob.data(), blob.size());
    pes6::ge::ge_state_apply_list(state, decoded);

    std::unique_ptr<pes6::ge::VulkanOffscreen> vk;
    std::unique_ptr<pes6::ge::GpuRenderer> gpu;
    if (!cpu) {
        vk = std::make_unique<pes6::ge::VulkanOffscreen>(width, height, true);
        if (!vk->valid()) {
            std::fprintf(stderr, "Vulkan: %s\n", vk->error().c_str());
            return 1;
        }
        if (!vk->has_swapchain()) {
            std::fprintf(stderr, "sin swapchain headless: usa --cpu\n");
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

    double raster_ms = 0.0, present_ms = 0.0;
    std::uint64_t pixels = 0;
    for (int frame = 0; frame < frames; ++frame) {
        const auto t0 = std::chrono::steady_clock::now();
        pes6::ge::ge_raster_list(state, blob.data(), blob.size(), 0u, 512u, 1u,
                                 g_vram.data(), g_vram.size());
        raster_ms += ms_since(t0);
        if (gpu != nullptr) {
            const auto t1 = std::chrono::steady_clock::now();
            gpu->present(0u);
            present_ms += ms_since(t1);
        }
        pixels += pes6::ge::ge_raster_last_stats().pixels;
    }
    const auto &stats = pes6::ge::ge_raster_last_stats();
    std::printf("%s frames=%d %ux%u raster=%.2fms present=%.2fms/frame "
                "(prims=%u tris=%u pixels=%llu fmt=%d %ux%u)\n",
                cpu ? "cpu" : "gpu", frames, width, height, raster_ms / frames,
                gpu != nullptr ? present_ms / frames : 0.0, stats.primitives,
                stats.triangles, static_cast<unsigned long long>(pixels),
                stats.texture_format, stats.texture_width, stats.texture_height);
    return 0;
}

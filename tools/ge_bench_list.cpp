// Banco de pruebas del coste de render con una lista real del juego.
//
//   ge_bench_list LISTA.bin [--repeat N] [--cpu] [--no-present]
//                 [--opaque] [--width W --height H]
//
// Coloca el volcado en 0x089D78C0 (donde el juego tiene la lista del menu),
// aplica su estado y rasteriza N frames sobre una VRAM sintetica.
//
// Con GPU se cronometra cada etapa por separado, todas en ms/frame:
//   raster   ge_raster_list: setup de triangulos en CPU (no toca Vulkan)
//   submit   GpuRenderer::flush(): grabacion del command buffer + submit + espera
//            del fence (con lavapipe, aqui se ejecuta el rasterizado por software)
//   present  GpuRenderer::present(): copia a la swapchain y queue present
//
// `--no-present` (alias `--submit`) hace raster + submit y se salta el present:
// asi se separa el coste de Vulkan del coste de presentar (lavapipe).
//
// La ruta CPU (`--cpu`) no tiene submit ni present: solo se mide el raster.
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "ge/ge_decode.hpp"
#include "ge/ge_gpu.hpp"
#include "ge/ge_list.hpp"
#include "ge/ge_raster.hpp"
#include "ge/ge_state.hpp"
#include "ge/ge_vulkan.hpp"
// GpuRenderer solo ofrece present(); para cronometrar el submit sin presentar
// se abre el acceso a flush() unicamente en esta herramienta. No se toca
// src/ge (lo comparten otros cambios en curso) y el layout de la clase no
// cambia: el #define solo afecta a los especificadores de acceso de la cabecera.
#define private public
#include "ge/ge_gpu_vk.hpp"
#undef private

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

void usage(const char *argv0) {
    std::fprintf(stderr,
                 "uso: %s LISTA.bin [OPCIONES]\n"
                 "  --repeat N, --frames N  frames a medir (por defecto 60)\n"
                 "  --cpu                   ruta CPU (sin Vulkan ni present)\n"
                 "  --no-present, --submit  GPU sin presentar a la swapchain\n"
                 "  --opaque                fuerza vertices opacos (alfa 0xFF)\n"
                 "  --width W --height H    tamano de la swapchain (512x272)\n",
                 argv0);
}

}  // namespace

int main(int argc, char **argv) {
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--help") == 0 || std::strcmp(argv[i], "-h") == 0) {
            usage(argv[0]);
            return 0;
        }
    }
    if (argc < 2) {
        usage(argv[0]);
        return 2;
    }
    const char *list_path = argv[1];
    int frames = 60;
    bool cpu = false;
    bool opaque = false;
    bool no_present = false;
    std::uint32_t width = 512, height = 272;
    for (int i = 2; i < argc; ++i) {
        if (std::strcmp(argv[i], "--cpu") == 0) cpu = true;
        else if (std::strcmp(argv[i], "--opaque") == 0) opaque = true;
        else if (std::strcmp(argv[i], "--no-present") == 0 ||
                 std::strcmp(argv[i], "--submit") == 0) no_present = true;
        else if ((std::strcmp(argv[i], "--repeat") == 0 ||
                  std::strcmp(argv[i], "--frames") == 0) && i + 1 < argc)
            frames = std::atoi(argv[++i]);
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
        if (!vk->has_swapchain() && !no_present) {
            std::fprintf(stderr, "sin swapchain headless: usa --cpu o --no-present\n");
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
    const bool presents = gpu != nullptr && !no_present;

    double raster_ms = 0.0, submit_ms = 0.0, present_ms = 0.0;
    std::uint64_t pixels = 0;
    for (int frame = 0; frame < frames; ++frame) {
        const auto t0 = std::chrono::steady_clock::now();
        pes6::ge::ge_raster_list(state, blob.data(), blob.size(), 0u, 512u, 1u,
                                 g_vram.data(), g_vram.size());
        raster_ms += ms_since(t0);
        if (gpu != nullptr) {
            // Grabacion + submit + espera del fence: el trabajo de Vulkan
            // (con lavapipe, el rasterizado) sin tocar la swapchain.
            const auto t1 = std::chrono::steady_clock::now();
            gpu->flush();
            submit_ms += ms_since(t1);
        }
        if (presents) {
            // flush() ya vacio los draws pendientes: esto mide solo copia a la
            // swapchain + queue present.
            const auto t2 = std::chrono::steady_clock::now();
            gpu->present(0u);
            present_ms += ms_since(t2);
        }
        pixels += pes6::ge::ge_raster_last_stats().pixels;
    }

    const auto &stats = pes6::ge::ge_raster_last_stats();
    const double total_ms = (raster_ms + submit_ms + present_ms) / frames;
    char present_txt[32];
    if (presents) std::snprintf(present_txt, sizeof present_txt, "%.2f", present_ms / frames);
    else std::snprintf(present_txt, sizeof present_txt, "-");
    std::printf("%s present=%s frames=%d %ux%u raster=%.2fms submit=%.2fms "
                "present=%sms total=%.2fms fps=%.1f "
                "(prims=%u tris=%u pixels=%llu fmt=%d %ux%u)\n",
                cpu ? "cpu" : "gpu", presents ? "on" : "off", frames, width, height,
                raster_ms / frames, submit_ms / frames, present_txt, total_ms,
                total_ms > 0.0 ? 1000.0 / total_ms : 0.0, stats.primitives,
                stats.triangles, static_cast<unsigned long long>(pixels),
                stats.texture_format, stats.texture_width, stats.texture_height);
    return 0;
}

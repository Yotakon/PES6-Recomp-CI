// Perfilado ligero del camino grafico (PES6_PERF=1).
//
// Mide por etapa para responder "por que no llega a 60": tiempo de setup del
// raster (CPU), subida de texturas, submit a Vulkan, present y frames por
// segundo. Sin dependencias y con coste despreciable cuando esta apagado.
#pragma once

#include <chrono>
#include <cstdint>

namespace pes6::ge {

enum class PerfSlot {
    RasterCpu,   // ge_raster_list: setup de triangulos en CPU
    GpuSubmit,   // espera del submit Vulkan por flush
    Present,     // present del frame (GPU o CPU)
    PresentCpu,  // conversion VRAM->RGBA cuando no hay GPU
    TexUpload,   // subida de una textura nueva a la GPU
    Draws,       // numero de draws enviados (contador)
    Triangles,   // numero de triangulos (contador)
    Flushes,     // numero de flush/submits (contador)
    Count,
};

// Lee PES6_PERF del entorno (una vez). Sin la variable todo queda desactivado.
void perf_init_from_env();
[[nodiscard]] bool perf_enabled();

void perf_time(PerfSlot slot, std::uint64_t nanoseconds);
void perf_count(PerfSlot slot, std::uint64_t amount = 1u);

// Marca un frame presentado; cada segundo imprime el resumen y reinicia.
void perf_frame();

// Cronometro RAII para una etapa.
class PerfTimer {
public:
    explicit PerfTimer(PerfSlot slot) : slot_(slot) {}
    ~PerfTimer();
    PerfTimer(const PerfTimer &) = delete;
    PerfTimer &operator=(const PerfTimer &) = delete;

private:
    PerfSlot slot_;
    std::chrono::steady_clock::time_point start_{std::chrono::steady_clock::now()};
};

}  // namespace pes6::ge

#include "ge/ge_perf.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>

namespace pes6::ge {
namespace {

bool g_enabled = false;
bool g_initialized = false;

std::uint64_t g_ns[static_cast<int>(PerfSlot::Count)]{};
std::uint64_t g_count[static_cast<int>(PerfSlot::Count)]{};
std::uint64_t g_frames = 0;
std::chrono::steady_clock::time_point g_last_report = std::chrono::steady_clock::now();

double ms(std::uint64_t ns, std::uint64_t n) {
    if (n == 0) return 0.0;
    return static_cast<double>(ns) / 1e6 / static_cast<double>(n);
}

}  // namespace

void perf_init_from_env() {
    if (g_initialized) return;
    g_initialized = true;
    const char *env = std::getenv("PES6_PERF");
    g_enabled = env != nullptr && env[0] != '0';
    g_last_report = std::chrono::steady_clock::now();
}

bool perf_enabled() {
    perf_init_from_env();
    return g_enabled;
}

void perf_time(PerfSlot slot, std::uint64_t nanoseconds) {
    // Nadie mas llamaba a perf_init_from_env(): g_enabled quedaba siempre a
    // false y el APK nunca emitia [perf] (ni PES6_PERF=1 servia de nada).
    if (!g_initialized) perf_init_from_env();
    if (!g_enabled) return;
    const int index = static_cast<int>(slot);
    g_ns[index] += nanoseconds;
    ++g_count[index];
}

void perf_count(PerfSlot slot, std::uint64_t amount) {
    // Nadie mas llamaba a perf_init_from_env(): g_enabled quedaba siempre a
    // false y el APK nunca emitia [perf] (ni PES6_PERF=1 servia de nada).
    if (!g_initialized) perf_init_from_env();
    if (!g_enabled) return;
    const int index = static_cast<int>(slot);
    g_count[index] += amount;
}

PerfTimer::~PerfTimer() {
    // Nadie mas llamaba a perf_init_from_env(): g_enabled quedaba siempre a
    // false y el APK nunca emitia [perf] (ni PES6_PERF=1 servia de nada).
    if (!g_initialized) perf_init_from_env();
    if (!g_enabled) return;
    const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now() - start_).count();
    perf_time(slot_, static_cast<std::uint64_t>(ns));
}

void perf_frame() {
    // Nadie mas llamaba a perf_init_from_env(): g_enabled quedaba siempre a
    // false y el APK nunca emitia [perf] (ni PES6_PERF=1 servia de nada).
    if (!g_initialized) perf_init_from_env();
    if (!g_enabled) return;
    ++g_frames;
    const auto now = std::chrono::steady_clock::now();
    const double elapsed = std::chrono::duration<double>(now - g_last_report).count();
    if (elapsed < 1.0) return;

    const double fps = static_cast<double>(g_frames) / elapsed;
    const auto avg = [](PerfSlot slot) {
        return ms(g_ns[static_cast<int>(slot)], g_count[static_cast<int>(slot)]);
    };
    const auto sum = [](PerfSlot slot) {
        return g_count[static_cast<int>(slot)];
    };
    std::fprintf(stderr,
                 "[perf] fps=%.1f frame=%.2fms raster=%.2fms submit=%.2fms "
                 "present=%.2fms cpuconv=%.2fms tex=%.2fms draws=%llu tris=%llu flushes=%llu\n",
                 fps, 1000.0 / (fps > 0.0 ? fps : 1.0), avg(PerfSlot::RasterCpu),
                 avg(PerfSlot::GpuSubmit), avg(PerfSlot::Present),
                 avg(PerfSlot::PresentCpu), avg(PerfSlot::TexUpload),
                 static_cast<unsigned long long>(sum(PerfSlot::Draws)),
                 static_cast<unsigned long long>(sum(PerfSlot::Triangles)),
                 static_cast<unsigned long long>(sum(PerfSlot::Flushes)));
    for (auto &value : g_ns) value = 0;
    for (auto &value : g_count) value = 0;
    g_frames = 0;
    g_last_report = now;
}

}  // namespace pes6::ge

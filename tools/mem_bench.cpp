// Mide el coste del acceso a memoria del AOT frente a un puntero crudo.
//
//   mem_bench [ACCESOS]
//
// Usa el AotFastView real de GuestMemory (el camino que emplea el codigo
// generado) y lo compara con `*(uint32_t*)` sobre el mismo buffer, con el mismo
// patron pseudoaleatorio. Sirve para saber si merece la pena el fastmem
// (mapear la RAM en su direccion y quitar comprobaciones).
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

#include "psprecomp/guest_memory.hpp"

// Stubs para enlazar guest_memory sin el runtime completo (solo diagnostico).
namespace psprecomp {
std::int32_t runtime_thread_uid() noexcept { return -1; }
std::uint32_t runtime_dispatch_pc() noexcept { return 0; }
const char *runtime_thread_name() noexcept { return ""; }
}  // namespace psprecomp

namespace {

constexpr std::uint32_t kBase = 0x08800000u;

std::uint64_t lcg(std::uint64_t &state) {
    state = state * 6364136223846793005ull + 1442695040888963407ull;
    return state >> 33u;
}

}  // namespace

int main(int argc, char **argv) {
    const long accesses = argc > 1 ? std::atol(argv[1]) : 4000000;
    psprecomp::GuestMemory memory;
    const auto view = memory.aot_fast_view();

    // Llena la RAM con un patron para que no todo sean ceros.
    for (std::uint32_t a = kBase; a < kBase + 0x1000000u; a += 4096u) {
        memory.store32(a, a ^ 0x5A5A5A5Au);
    }

    std::uint64_t state = 0x123456789ABCDEFull;
    std::uint64_t sum_view = 0;
    auto t0 = std::chrono::steady_clock::now();
    for (long i = 0; i < accesses; ++i) {
        const std::uint32_t a = kBase + static_cast<std::uint32_t>(lcg(state) & 0x0FFFFFCu);
        sum_view += view.aot_load32(a);
    }
    const double ms_view = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - t0).count();

    const auto *raw = reinterpret_cast<const std::uint32_t *>(memory.bytes().data());
    state = 0x123456789ABCDEFull;  // misma secuencia de direcciones
    std::uint64_t sum_raw = 0;
    t0 = std::chrono::steady_clock::now();
    for (long i = 0; i < accesses; ++i) {
        const std::uint32_t off = static_cast<std::uint32_t>(lcg(state) & 0x0FFFFFCu) / 4u;
        sum_raw += raw[off];
    }
    const double ms_raw = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - t0).count();

    std::printf("accesos=%ld  view=%.1f ms (%.1f ns/acceso)  raw=%.1f ms (%.1f ns/acceso)  "
                "coste extra=%.1f ns (x%.2f)\n",
                accesses, ms_view, ms_view * 1e6 / accesses, ms_raw,
                ms_raw * 1e6 / accesses, (ms_view - ms_raw) * 1e6 / accesses,
                ms_view / ms_raw);
    std::printf("(sumas de control: %llu %llu)\n",
                static_cast<unsigned long long>(sum_view),
                static_cast<unsigned long long>(sum_raw));
    return 0;
}

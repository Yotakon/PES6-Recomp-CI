// Estado de botones compartido entre el host Android y el HLE de sceCtrl.
//
// El core registra sceCtrlReadBufferPositive (0x1F803938) y
// sceCtrlPeekBufferPositive (0x6A2774F3) leyendo una variable interna de
// hle_core.cpp que no es accesible desde fuera. Runtime::register_hle reemplaza
// la entrada, asi que este fichero registra versiones propias sobre el estado
// atomico y deja hle_core.cpp intacto.
#include "input.hpp"

#include <atomic>
#include <chrono>

#include "psprecomp/runtime.hpp"

namespace psprecomp {
void pes6_ctrl_wait_sample(Runtime &rt);  // hle_core.cpp
}

namespace {

std::atomic<std::uint32_t> g_touch{0};
std::atomic<std::uint32_t> g_gamepad{0};
std::atomic<std::uint8_t> g_pad_lx{128};
std::atomic<std::uint8_t> g_pad_ly{128};
const auto g_t0 = std::chrono::steady_clock::now();

std::uint32_t now_ms() {
    const auto d = std::chrono::steady_clock::now() - g_t0;
    return static_cast<std::uint32_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(d).count());
}

void ctrl_read(psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx) {
    const std::uint32_t dst = ctx.gpr[4];
    if (dst != 0u) {
        rt.memory().store32(dst, now_ms());
        rt.memory().store32(dst + 4u, g_touch.load(std::memory_order_relaxed) |
                                          g_gamepad.load(std::memory_order_relaxed));
        rt.memory().store8(dst + 8u, g_pad_lx.load(std::memory_order_relaxed));
        rt.memory().store8(dst + 9u, g_pad_ly.load(std::memory_order_relaxed));
        rt.memory().store8(dst + 10u, 0u);
        rt.memory().store8(dst + 11u, 0u);
    }
    ctx.gpr[2] = 1u;
}

// ReadBuffer* espera la muestra del siguiente vblank; Peek* no bloquea.
void ctrl_read_blocking(psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx) {
    ctrl_read(rt, ctx);
    psprecomp::pes6_ctrl_wait_sample(rt);
}

}  // namespace

extern "C" void pes6_set_buttons(std::uint32_t mask) {
    g_touch.store(mask, std::memory_order_relaxed);
}

extern "C" std::uint32_t pes6_get_buttons() {
    return g_touch.load(std::memory_order_relaxed) |
           g_gamepad.load(std::memory_order_relaxed);
}

extern "C" void pes6_set_gamepad_buttons(std::uint32_t mask) {
    g_gamepad.store(mask, std::memory_order_relaxed);
}

extern "C" void pes6_set_gamepad_axes(std::uint8_t lx, std::uint8_t ly) {
    g_pad_lx.store(lx, std::memory_order_relaxed);
    g_pad_ly.store(ly, std::memory_order_relaxed);
}

namespace psprecomp {

void pes6_install_input(Runtime &runtime) {
    runtime.register_hle("sceCtrl", 0x1F803938u, ctrl_read_blocking);  // ReadBufferPositive
    runtime.register_hle("sceCtrl", 0x6A2774F3u, ctrl_read);          // PeekBufferPositive
}

}  // namespace psprecomp

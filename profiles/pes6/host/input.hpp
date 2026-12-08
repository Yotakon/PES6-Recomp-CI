// Entrada de mando del host Android.
//
// El estado lo escribe la capa Java (touch) o SDL (gamepad) y lo lee el HLE de
// sceCtrl, que se registra aqui DESPUES de pes6_install_core_hle: register_hle
// reemplaza la entrada del core, asi que no hace falta tocar hle_core.cpp.
#pragma once

#include <cstdint>

namespace psprecomp {
class Runtime;
}

// Mascara de botones en el formato de sceCtrl (CTRL_*). Pensada para JNI/SDL.
extern "C" void pes6_set_buttons(std::uint32_t mask);
extern "C" std::uint32_t pes6_get_buttons();
// Mascara adicional para un gamepad fisico; se OR con la del touch.
extern "C" void pes6_set_gamepad_buttons(std::uint32_t mask);
// Sticks del gamepad (0-255, centro 128). El touch no los usa.
extern "C" void pes6_set_gamepad_axes(std::uint8_t lx, std::uint8_t ly);

namespace psprecomp {

// Sustituye los handlers de sceCtrlReadBufferPositive/PeekBufferPositive para
// devolver el estado atomico anterior. Llamar tras pes6_install_core_hle.
void pes6_install_input(Runtime &runtime);

}  // namespace psprecomp

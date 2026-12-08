// HLE de los modulos que faltaban en PES 6 PSP: ModuleMgr, sceUtility y sceMpeg.
#pragma once

#include <cstdint>

namespace psprecomp {

class Runtime;

// Registra un overlay cargado por el loader del juego para que
// sceKernelGetModuleIdByAddress devuelva su UID. Se llama desde el HLE de
// sceIoRead al detectar la cabecera MWo3.
void pes6_note_overlay_module(const char *name, std::uint32_t load_address,
                              std::uint32_t text_size, std::uint32_t data_size);

// Registra ModuleMgrForUser, sceUtility (guardado, dialogos y OSK), sceMpeg y
// los stubs definitivos de red. Se llama despues de los HLE de nucleo.
void pes6_install_extra_hle(Runtime &rt);

// Interrupcion de vblank (SubIntr 30): el juego registra un manejador que
// despierta hilos de audio/sincronizacion en cada vblank. Se invoca desde el
// HLE de sceDisplayWaitVblank*.
struct AllegrexContext;
void pes6_fire_vblank_handler(Runtime &rt, AllegrexContext &caller);
void pes6_vblank_tick(Runtime &rt);

}  // namespace psprecomp

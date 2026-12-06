// HLE de los modulos que faltaban en PES 6 PSP: ModuleMgr, sceUtility y sceMpeg.
#pragma once

namespace psprecomp {

class Runtime;

// Registra ModuleMgrForUser, sceUtility (guardado, dialogos y OSK) y sceMpeg.
// Se llama despues de los HLE de nucleo; las entradas sustituyen a los stubs.
void pes6_install_extra_hle(Runtime &rt);

}  // namespace psprecomp

// Registro de reanudacion para el corpus generado con `psp_recomp --auto`.
//
// El modo --auto emite todas las instrucciones de .text con un despachador
// local por unidad, asi que no hacen falta los trampolines de
// `resume_stubs.cpp` (que solo existen para el corpus manual por funciones).
// Este archivo sustituye a resume_stubs.cpp en ese caso y en el bootstrap sin
// corpus, y evita referencias a sub_<pc>_entry que no se generan.

#include "psprecomp/runtime.hpp"

namespace psprecomp {

void register_pes6_resume(Runtime &) {}

}  // namespace psprecomp

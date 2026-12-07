// Bootstrap sin corpus: el perfil se compila solo para comprobar la cadena.
// `main.cpp` espera el registro AOT y el de reanudacion; aqui van vacios para
// que el ejecutable enlace sin el corpus generado.

#include "psprecomp/runtime.hpp"

namespace psprecomp {

void register_generated_functions(Runtime &) {}
void register_pes6_resume(Runtime &) {}

}  // namespace psprecomp

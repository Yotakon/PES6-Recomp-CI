#include "overlay_aot.hpp"

namespace psprecomp {

// Sin corpus AOT de overlays (profiles/pes6/overlays/generated/), el cargador
// puede llamar igualmente a registrar_overlay_aot: devuelve false y el juego
// sigue hasta la primera funcion del overlay no recompilada.
bool registrar_overlay_aot(Runtime &, const char *) {
    return false;
}

} // namespace psprecomp

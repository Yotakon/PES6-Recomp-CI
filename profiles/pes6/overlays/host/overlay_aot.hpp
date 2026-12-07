#pragma once

namespace psprecomp {
class Runtime;

// Registra en el Runtime las funciones AOT del overlay.
// `nombre` es el basename sin `.ovl` ("game", "bootset", "select1"...).
// Devuelve false si el overlay no tiene corpus generado.
//
// Varios overlays comparten ventana de carga. El host debe envolver la llamada
// en Runtime::begin_overlay_registration(id)/end_overlay_registration(): así
// las entradas van a la tabla de ese overlay y no al mapa global del EBOOT,
// donde una recarga de la ventana dejaria vivo el AOT del módulo anterior.
// Activarlo (Runtime::activate_overlay) es cosa del hook de montaje.
bool registrar_overlay_aot(Runtime &runtime, const char *nombre);

} // namespace psprecomp

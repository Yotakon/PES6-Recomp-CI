#pragma once

namespace psprecomp {
class Runtime;

// Registra en el Runtime las funciones AOT del overlay ya copiado a RAM.
// `nombre` es el basename sin `.ovl` ("game", "bootset", "select1"...).
// Devuelve false si el overlay no tiene corpus generado.
//
// Varios overlays comparten ventana de carga: cada llamada sobrescribe las
// entradas de esa ventana, por lo que hay que invocarla justo después de
// montar el módulo y antes de ejecutar su primera función.
bool registrar_overlay_aot(Runtime &runtime, const char *nombre);

} // namespace psprecomp

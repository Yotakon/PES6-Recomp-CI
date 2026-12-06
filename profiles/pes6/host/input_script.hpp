// Guion de entrada reproducible para el host nativo (PES6_INPUT_SCRIPT).
//
// Cada linea del fichero es un evento:
//
//     <despacho> <botones> <lx> <ly>
//
// con un `dispatch` opcional delante (acepta `dispatch 12000000 0x4000 128 200`
// y `12000000 0x4000 128 200`). `botones` en hex (0x...) o decimal; `lx`/`ly`
// en 0..255. Se admiten comentarios con `#`, de linea completa o al final.
//
// El evento activo es el ultimo cuyo despacho es <= el despacho actual; se
// mantiene hasta el siguiente evento (no hay `hold`/`release` en el formato del
// doc: la persistencia ya es el "hold").
//
// El estado vive solo en input_script.cpp. La carga se hace una vez antes de
// empezar a despachar; apply/reset se llaman desde el hilo de despacho.
#pragma once

#include <cstdint>
#include <cstddef>

extern "C" {

// Carga y valida el guion. Devuelve false (y deja el modulo sin guion) si la
// ruta es nula/vacia, no se puede abrir, esta vacia o tiene una linea invalida.
// En ese caso informa por stderr de la linea que falla.
bool pes6_input_load(const char *path);

// Aplica el estado del guion para el despacho indicado. Escribe siempre en las
// salidas no nulas. Sin guion, o antes del primer evento, deja
// buttons=0, lx=128, ly=128 (reposo). Si el guion define dos eventos en el
// mismo despacho, gana el ultimo del fichero.
void pes6_input_apply(std::uint64_t dispatch, std::uint32_t *buttons,
                      std::uint8_t *lx, std::uint8_t *ly);

// Olvida el guion cargado. Tras esto apply vuelve a los valores de reposo.
void pes6_input_reset();

// Consultas de apoyo para el host (log de `[input]`, diagnostico).
bool pes6_input_loaded();
std::size_t pes6_input_event_count();
// Indice (0-based) del evento activo para el ultimo dispatch aplicado, o -1 si
// no hay ninguno. Sirve para registrar solo en los cambios de evento.
int pes6_input_active_index();

}  // extern "C"

// Estado del GE reconstruido a partir de display lists (fase G2: medir, sin
// dibujar todavia).
//
// El GE es un banco de registros: cada comando lleva su opcode en el byte alto y
// un inmediato de 24 bits, y el ultimo valor escrito gana. Aqui se guarda ese
// inmediato en `regs[opcode]` y se cuentan las formas (PRIM y vertices) para
// decidir despues que necesita el backend. Los registros persisten entre listas
// (como el hardware); `ge_state_begin_list` solo limpia los contadores de la
// lista actual. El histograma de opcodes se acumula ademas en contadores
// globales para resumir el arranque.
//
// HIPOTESIS medidas en este repositorio (capturas propias, sin tabla externa):
//   0x04 PRIM  : tipo en bits 16-18; numero de vertices en bits 0-15.
//                Medido: 0x04060010 = tipo 6 (rectangulos), 16 vertices, y el
//                hueco de datos siguiente mide 16x12 B.
//   0x01 VADDR : carga de direccion de vertices; se cuenta cada comando, no se
//                interpreta cada uno como un vertice.
//   0x08 JUMP  : salta por encima de los datos de vertices (0x089D78C0 ->
//                0x089D7988). Las sublistas (0x0A/0x0B CALL, 0x0F RET) no se
//                siguen en esta fase.
//   0x0C/0x0D  : terminadores finish/end (los da ge_decode).
//   0x0F RET   : retorno de sublista; solo se cuenta, no se sigue el flujo.
//
// No hay decodificacion de sublistas en esta fase: una lista se recorre lineal
// hasta 0x0C/0x0D igual que ge_decode.
#pragma once

#include <cstdint>
#include <string>

#include "ge/ge_decode.hpp"

namespace pes6::ge {

struct GeState {
    std::uint32_t regs[256]{};       // ultimo inmediato visto por opcode
    std::uint32_t prim_count{};      // comandos 0x04 de la lista actual
    std::uint32_t prim_vertices{};   // suma del campo de vertices de esos PRIM
    std::uint32_t prim_types[8]{};   // histograma de tipos PRIM (imm & 7)
    std::uint32_t commands{};        // comandos aplicados (incluye terminador)
    std::uint32_t vaddr_commands{};  // comandos 0x01 (cargas de VADDR)
    std::uint32_t call_count{};      // 0x08
    std::uint32_t ret_count{};       // 0x0F
    std::uint32_t finish_count{};    // 0x0C
    std::uint32_t end_count{};       // 0x0D
    std::uint64_t opcodes[256]{};    // histograma de la lista actual
};

// Estado a cero (registros y contadores).
void ge_state_reset(GeState &state);

// Pone a cero los contadores de la lista actual; conserva `regs`.
void ge_state_begin_list(GeState &state);

// Aplica una palabra de comando (opcode en el byte alto, inmediato en 24 bits).
void ge_state_apply_command(GeState &state, std::uint32_t word);

// Aplica los comandos decodificados y el terminador, si lo hay.
void ge_state_apply_list(GeState &state, const DecodedList &list);

// Contadores globales del proceso (histograma acumulado de todas las listas).
void ge_state_global_reset();
std::uint64_t ge_state_global_commands();
std::uint64_t ge_state_global_prim();
std::uint64_t ge_state_global_vertices();
std::uint64_t ge_state_global_opcode(std::uint8_t opcode);

// Resumen de una linea con los contadores de la lista y los opcodes mas
// frecuentes (los que empatan se cortan por codigo; se anade `opcodes_more`).
std::string ge_state_summary(const GeState &state);

// Resumen de los contadores globales.
std::string ge_state_global_summary();

}  // namespace pes6::ge

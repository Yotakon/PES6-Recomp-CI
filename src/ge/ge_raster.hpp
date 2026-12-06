// Rasterizador por CPU de las listas GE (paso 2: geometria plana, sin
// texturas, sin blending y sin depth).
//
// Se interpreta el flujo real que ejecuta el GE dentro de una lista:
//   0x10 BASE, 0x08 JUMP (destino 0x08xxxxxx | imm), 0x0A CALL / 0x0B RET,
//   0x0C END, 0x0F FINISH, 0x12 VTYPE, 0x01 VADDR, 0x04 PRIM y 0xE2-0xE5 color.
// Los vertices NO estan incrustados en el flujo de comandos: VADDR apunta a
// RAM/EDRAM del guest y PRIM consume `count` vertices de `stride` bytes desde
// esa direccion. El host instala un lector de memoria (ge_raster_set_memory_reader)
// para resolverlos; sin lector solo funcionan los vertices que caigan dentro de
// `cmds` (comparacion de punteros).
//
// HIPOTESIS medidas con PES 6 (boot propio, listas 0x089D78C0 / 0x089D7988):
//   - VTYPE 0x0080011C: bit 23 = through (coordenadas ya de pantalla),
//     color_type=7 (8888 por vertice), position_type=2 (int16 XYZ),
//     tc_type=0. Orden de campos (GE): color u32 en +0, XYZ s16 en +4..+9,
//     stride alineado a 4 = 12 bytes.
//   - PRIM imm: bits 16-18 = tipo, bits 0-15 = numero de vertices. Evidencia:
//     0x04060010 -> tipo 6 (rectangulos), 16 vertices; con stride 12 ocupa
//     192 B, justo el hueco de datos entre la cabecera y la sublista.
//     OJO: ge_state.cpp usa la hipotesis inversa (tipo en imm&7, vertices en
//     imm>>16); aqui se usa la disposicion del hardware porque es la que encaja
//     con los datos medidos.
//   - Tipos de primitiva del GE: 0 puntos, 1 lineas, 2 tira de lineas,
//     3 triangulos, 4 tira de triangulos, 5 abanico, 6 rectangulos/sprites.
//     La tarea pedia ademas 0/1/2 como triangulos/tira/abanico; se aceptan como
//     alias permisivo (no aparecen en las listas del arranque).
//   - Color plano: primer 0xE2-0xE5 con alfa distinto de cero; si los cuatro
//     son transparentes/negros se usa una paleta de depuracion por triangulo
//     (PES6_GE_RASTER_DEBUG=0 la desactiva). Sin esto el "clear" del juego
//     (vertices negros) dejaria el PPM negro y no se podria verificar nada.
//
// Framebuffer: `fb_addr` es el OFFSET dentro de `vram` (igual que Presenter),
// `fb_stride` en pixeles, `fb_format` 0=565,1=5551,2=4444,3=8888. Recorte
// 512x272. Solo escritura de color; no se lee nada del framebuffer.
#pragma once

#include <cstddef>
#include <cstdint>

#include "ge/ge_state.hpp"

namespace pes6::ge {

// Lector de memoria del guest: devuelve `length` bytes contiguos o nullptr.
// `user` es opaco (el Runtime del host). Se instala una vez.
using GeMemoryReader = const std::uint8_t *(*)(void *user, std::uint32_t address,
                                               std::size_t length);
void ge_raster_set_memory_reader(GeMemoryReader reader, void *user);

struct GeRasterStats {
    std::uint32_t primitives = 0;       // comandos PRIM con geometria
    std::uint32_t triangles = 0;        // triangulos rasterizados
    std::uint64_t pixels = 0;           // pixeles realmente escritos
    std::uint32_t vertices = 0;         // vertices decodificados
    std::uint32_t jumps = 0;            // saltos seguidos (0x08)
    std::uint32_t clipped_triangles = 0;// triangulos descartados por area/degenerados
    bool ended = false;                 // se alcanzo END/FINISH
    bool used_debug_color = false;      // no habia color plano valido
};

// Rasteriza una lista en la VRAM del guest. `vram` es la base de la region que
// contiene el framebuffer (RAM 0x08000000 o EDRAM 0x04000000) y `fb_addr` el
// offset de `sceDisplaySetFrameBuf` dentro de esa region.
void ge_raster_list(GeState &state, const std::uint8_t *cmds, std::size_t len,
                    std::uint32_t fb_addr, std::uint32_t fb_stride,
                    std::uint32_t fb_format, std::uint8_t *vram,
                    std::size_t vram_size);

// Estadisticas de la ultima llamada a ge_raster_list.
const GeRasterStats &ge_raster_last_stats();

}  // namespace pes6::ge

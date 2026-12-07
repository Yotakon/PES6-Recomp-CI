// Rasterizador por CPU de las listas GE (paso 3: color real, texturas y
// vertices; sin blending ni depth).
//
// Se interpreta el flujo real que ejecuta el GE dentro de una lista:
//   0x10 BASE, 0x08 JUMP, 0x0A CALL / 0x0B RET, 0x0C END, 0x0F FINISH,
//   0x12 VTYPE, 0x01 VADDR, 0x02 IADDR y 0x04 PRIM.
// Los vertices NO estan incrustados en el flujo de comandos: VADDR apunta a
// RAM/EDRAM del guest y PRIM consume `count` vertices de `stride` bytes desde
// esa direccion (o `count` indices de IADDR si VTYPE lleva indices). El host
// instala un lector de memoria (ge_raster_set_memory_reader) para resolverlos.
//
// Registros del GE usados (nombres de la PSP; la tarea citaba 0x9C-0x9F para
// TBP/TBW, pero el hardware usa esos para FBP/FBW/ZBP/ZBW):
//   0xA0-0xA7 TBP0-7 (puntero de textura, 16 B alineado)
//   0xA8-0xAF TBW0-7 (bits 0-15 ancho en pixeles; bits 16-20 parte alta del
//            puntero)
//   0xB8-0xBF TSIZE0-7 (log2 ancho en bits 0-3, log2 alto en 8-11)
//   0xC2 TMODE (bit 0 = swizzle), 0xC3 TPSM (0=565,1=5551,2=4444,3=8888,
//            4=CLUT4,5=CLUT8,6/7 sin soporte), 0xC5 CMODE (formato de paleta,
//            shift, mascara y offset), 0xC7 TWRAP (S=bits 0-1, T=bits 8-9)
//   0xB0/0xB1 CBP/CBPH (puntero de la paleta).
// Tambien se leen 0x48-0x4B (escala/offset de UV) cuando el vertice no es
// through. Las matrices de transformacion NO se implementan: si aparece un
// VTYPE sin through se avisa una vez y se degrada a coordenadas de pantalla.
//
// HIPOTESIS medidas con PES 6 (boot propio, listas 0x089D78C0 / 0x089D7988):
//   - VTYPE 0x0080011C: bit 23 = through (coordenadas ya de pantalla),
//     color_type=7 (8888 por vertice), position_type=2 (int16 XYZ),
//     tc_type=0, index_type=0. Orden de campos (GE): color u32 en +0,
//     XYZ s16 en +4..+9, stride alineado a 4 = 12 bytes.
//   - PRIM imm: bits 16-18 = tipo, bits 0-15 = numero de vertices. Evidencia:
//     0x04060010 -> tipo 6 (rectangulos), 16 vertices; con stride 12 ocupa
//     192 B, justo el hueco de datos entre la cabecera y la sublista.
//     OJO: ge_state.cpp usa la hipotesis inversa; aqui se usa la del hardware.
//   - Tipos de primitiva del GE: 0 puntos, 1 lineas, 2 tira de lineas,
//     3 triangulos, 4 tira de triangulos, 5 abanico, 6 rectangulos/sprites.
//   - Color: se usa el color por vertice real (Gouraud) y se modula con la
//     textura. Alfa 0 = transparente. Si la lista no tiene color valido no se
//     escribe nada. 0xE2-0xE5 son DITH0-3 del GE, NO colores de material; la
//     heuristica anterior que los decodificaba como RGBA4444 era incorrecta.
//   - Paleta de depuracion: solo con PES6_GE_RASTER_DEBUG=1. Con el modo
//     normal el PPM conserva exactamente lo que el juego haya dibujado.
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
    std::uint32_t textured_primitives = 0;   // PRIM con textura valida
    std::uint32_t unsupported_textures = 0;  // TPSM sin soporte o ilegible
    std::uint32_t colored_primitives = 0;    // PRIM con algun color de vertice
    std::uint32_t uncolored_primitives = 0;  // sin color y sin textura
    std::uint32_t index_primitives = 0;      // PRIM con indices (IADDR)
    std::uint32_t transform_ignored = 0;     // VTYPE sin through (degradado)
    std::uint32_t texture_width = 0;         // primera textura valida de la lista
    std::uint32_t texture_height = 0;
    int texture_format = -1;                 // 0..7 (TPSM)
    bool texture_swizzled = false;
    std::uint64_t sampled_texels = 0;        // muestras de textura leidas
    std::uint64_t transparent_pixels = 0;    // descartados por alfa 0 / sin color
    std::uint32_t first_vertex_color = 0;    // RGBA empaquetado (R en byte bajo)
    std::uint32_t distinct_vertex_colors = 0;
    bool ended = false;                      // se alcanzo END/FINISH
    bool used_vertex_color = false;
    bool used_texture_color = false;
    bool used_debug_color = false;           // se uso la paleta de depuracion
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

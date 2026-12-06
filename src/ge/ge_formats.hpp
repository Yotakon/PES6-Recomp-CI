// Formatos de pixel del GE: conversion a RGBA8, CLUT y swizzle.
//
// El GE guarda texturas en la EDRAM con formatos empaquetados (5551, 565, 4444),
// a 4 u 8 bits por pixel con paleta (CLUT) y, opcionalmente, con las filas
// troceadas en bloques de 8x8 (swizzle). Estas funciones son puras: no tocan
// Vulkan ni el guest, y se prueban con patrones sinteticos.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace pes6::ge {

enum class PixelFormat {
    Psm5650,  // 16 bits, sin alfa
    Psm5551,  // 16 bits, 1 bit de alfa
    Psm4444,  // 16 bits, 4 bits por canal
    Psm8888,  // 32 bits
};

// Decodifica un pixel de 16 bits a RGBA8 (alfa 255 si el formato no la tiene).
void decode16(std::uint16_t value, PixelFormat format, std::uint8_t out[4]);

// Decodifica un pixel de 32 bits a RGBA8.
void decode32(std::uint32_t value, std::uint8_t out[4]);

// Desplazamiento de un pixel en una textura con swizzle PSP (bloques de 8x8
// partidos en cuatro baldosas de 4x4). `width` debe ser potencia de dos.
std::size_t swizzle_offset(std::uint32_t x, std::uint32_t y, std::uint32_t width);

// Convierte una textura completa a RGBA8.
//
//   src/src_len  bytes del guest (formato empaquetado)
//   width,height dimensiones en pixeles
//   format       formato del pixel
//   swizzled     filas en bloques de 8x8
//   clut         paleta RGBA4444 (solo para formatos con paleta)
//   index_bits   4 u 8 si la textura es indexada; 0 si no
bool convert_texture(const std::uint8_t *src, std::size_t src_len,
                     std::uint32_t width, std::uint32_t height,
                     PixelFormat format, bool swizzled,
                     const std::uint32_t *clut, std::size_t clut_entries,
                     unsigned index_bits, std::vector<std::uint8_t> &out);

}  // namespace pes6::ge

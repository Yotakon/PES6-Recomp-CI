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
//
// decode16 conserva el orden de canales que venia usando el Presenter
// (R en los bits altos de 565/4444). El GE real usa el orden BGR de la PSP
// (R en los bits bajos); para datos del juego hay que usar decode_ge16.
void decode16(std::uint16_t value, PixelFormat format, std::uint8_t out[4]);

// Decodifica un pixel de 32 bits a RGBA8.
void decode32(std::uint32_t value, std::uint8_t out[4]);

// Orden real del GE (PSP): 565 = BBBBBGGGGGGRRRRR,
// 5551 = ABBBBBGGGGGRRRRR, 4444 = AAAABBBBGGGGRRRR,
// 8888 = AAAAAAAABBBBBBBBGGGGGGGGRRRRRRRR (bytes RGBA en memoria).
void decode_ge16(std::uint16_t value, PixelFormat format, std::uint8_t out[4]);
void decode_ge32(std::uint32_t value, std::uint8_t out[4]);

// Desplazamiento de un pixel (16 bits por pixel) en una textura con swizzle
// PSP. `width` en pixeles y potencia de dos. Los bytes se agrupan en bloques
// de 16 B x 8 filas; para 16 bpp cada bloque es de 8x8 pixeles.
std::size_t swizzle_offset(std::uint32_t x, std::uint32_t y, std::uint32_t width);

// Desplazamiento en bytes del pixel que contiene `byte_x`/`y` para cualquier
// formato: bloque de 16 B x 8 filas. `row_bytes` es el ancho de fila en bytes
// (TBW * bits/8). Es la formula que usa el GE (VPU/PSP).
std::size_t swizzle_offset_bytes(std::uint32_t byte_x, std::uint32_t y,
                                 std::uint32_t row_bytes);

// Bytes que ocupa una textura segun su formato, incluido el relleno de los
// bloques de swizzle. Devuelve 0 si la descripcion no es valida.
std::size_t texture_bytes(std::uint32_t width, std::uint32_t height,
                          std::uint32_t buffer_width, unsigned bits_per_pixel,
                          bool swizzled);

// Vista de una textura del GE ya resuelta contra la memoria del guest.
struct TextureView {
    const std::uint8_t *data = nullptr;
    std::size_t size = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t buffer_width = 0;
    int format = 0;                 // 0=565,1=5551,2=4444,3=8888,4=CLUT4,5=CLUT8
    bool swizzled = false;
    const std::uint8_t *clut = nullptr;
    std::size_t clut_size = 0;
    int clut_format = 0;            // 0=565,1=5551,2=4444,3=8888
    unsigned clut_shift = 0;
    unsigned clut_mask = 0;
    unsigned clut_start = 0;        // en entradas de paleta
};

// Convierte una textura del GE a RGBA8. Devuelve false si el formato no esta
// soportado (DXT/indexados de 16/32 bits) o si faltan datos. Un indice de
// paleta fuera de rango deja el texel con alfa 0 (transparente).
bool decode_texture_rgba(const TextureView &texture, std::vector<std::uint8_t> &out);

// Convierte una textura completa a RGBA8.
//
//   src/src_len  bytes del guest (formato empaquetado)
//   width,height dimensiones en pixeles
//   format       formato del pixel
//   swizzled     filas en bloques de 16 B x 8
//   clut         paleta RGBA4444 (solo para formatos con paleta)
//   index_bits   4 u 8 si la textura es indexada; 0 si no
bool convert_texture(const std::uint8_t *src, std::size_t src_len,
                     std::uint32_t width, std::uint32_t height,
                     PixelFormat format, bool swizzled,
                     const std::uint32_t *clut, std::size_t clut_entries,
                     unsigned index_bits, std::vector<std::uint8_t> &out);

}  // namespace pes6::ge

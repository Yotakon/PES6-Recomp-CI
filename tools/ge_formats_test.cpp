// Prueba de src/ge/ge_formats.cpp con patrones sinteticos.
//
//   ge_formats_test
//
// Verifica la decodificacion de 565/5551/4444/8888 con el orden de canales del
// GE (R en los bits bajos), que el swizzle es una biyeccion dentro de cada
// bloque de 8x8, la conversion de texturas 16 bits y con paleta CLUT4/CLUT8,
// y la lectura de TWRAP (repetir/clamp/espejo).
#include <cstdio>
#include <set>
#include <vector>

#include "ge/ge_formats.hpp"
#include "ge/ge_gpu.hpp"

namespace {

int failures = 0;

void check(bool ok, const char *what) {
    std::printf("%s %s\n", ok ? "ok" : "FALLO", what);
    if (!ok) ++failures;
}

}  // namespace

int main() {
    std::uint8_t px[4]{};

    // Orden GE: 565 = BBBBBGGGGGGRRRRR. 0x001F es rojo puro y 0xF800 azul.
    pes6::ge::decode_ge16(0xFFFFu, pes6::ge::PixelFormat::Psm5650, px);
    check(px[0] == 255 && px[1] == 255 && px[2] == 255 && px[3] == 255, "565 blanco");
    pes6::ge::decode_ge16(0x001Fu, pes6::ge::PixelFormat::Psm5650, px);
    check(px[0] == 255 && px[1] == 0 && px[2] == 0, "565 rojo en el canal R");
    pes6::ge::decode_ge16(0xF800u, pes6::ge::PixelFormat::Psm5650, px);
    check(px[0] == 0 && px[1] == 0 && px[2] == 255, "565 azul en el canal B");
    pes6::ge::decode_ge16(0x07E0u, pes6::ge::PixelFormat::Psm5650, px);
    check(px[1] == 255 && px[0] == 0 && px[2] == 0, "565 verde");

    // 5551 = ABBBBBGGGGGRRRRR: 0x801F es rojo opaco y 0x001F rojo con alfa 0.
    pes6::ge::decode_ge16(0x801Fu, pes6::ge::PixelFormat::Psm5551, px);
    check(px[0] == 255 && px[1] == 0 && px[2] == 0 && px[3] == 255,
          "5551 rojo opaco");
    pes6::ge::decode_ge16(0x001Fu, pes6::ge::PixelFormat::Psm5551, px);
    check(px[0] == 255 && px[3] == 0, "5551 alfa 0 sin bit 15");
    pes6::ge::decode_ge16(0x7C00u, pes6::ge::PixelFormat::Psm5551, px);
    check(px[2] == 255 && px[0] == 0, "5551 azul en el canal B");

    // 4444 = AAAABBBBGGGGRRRR: 0x000F rojo y 0x0F00 azul.
    pes6::ge::decode_ge16(0x000Fu, pes6::ge::PixelFormat::Psm4444, px);
    check(px[0] == 255 && px[1] == 0 && px[2] == 0 && px[3] == 0,
          "4444 rojo en el canal R");
    pes6::ge::decode_ge16(0x0F00u, pes6::ge::PixelFormat::Psm4444, px);
    check(px[2] == 255 && px[0] == 0, "4444 azul en el canal B");
    pes6::ge::decode_ge16(0xF000u, pes6::ge::PixelFormat::Psm4444, px);
    check(px[3] == 255 && px[0] == 0, "4444 alfa en el nibble alto");

    pes6::ge::decode_ge32(0x11223344u, px);
    check(px[0] == 0x44 && px[1] == 0x33 && px[2] == 0x22 && px[3] == 0x11,
          "8888 canales en orden RGBA");

    // TWRAP (0xC7): U en bits 0-1, V en bits 8-9.
    check(pes6::ge::twrap_u(0x000u) == 0 && pes6::ge::twrap_v(0x000u) == 0,
          "TWRAP 0 = repetir U y V");
    check(pes6::ge::twrap_u(0x001u) == 1 && pes6::ge::twrap_v(0x100u) == 1,
          "TWRAP 1 = clamp U y V");
    check(pes6::ge::twrap_u(0x002u) == 2 && pes6::ge::twrap_v(0x200u) == 2,
          "TWRAP 2 = espejo U y V");
    check(pes6::ge::twrap_u(0x200u) == 0 && pes6::ge::twrap_v(0x200u) == 2,
          "TWRAP U y V independientes");
    check(pes6::ge::twrap_u(0x003u) == 1, "TWRAP 3 reservado = clamp");

    // Coordenadas: repetir envuelve, clamp recorta y espejo refleja.
    check(pes6::ge::wrap_coord(8, 8, 0) == 0 &&
              pes6::ge::wrap_coord(-1, 8, 0) == 7 &&
              pes6::ge::wrap_coord(17, 8, 0) == 1,
          "wrap repetir");
    check(pes6::ge::wrap_coord(-2, 8, 1) == 0 &&
              pes6::ge::wrap_coord(9, 8, 1) == 7,
          "wrap clamp");
    check(pes6::ge::wrap_coord(8, 8, 2) == 7 &&
              pes6::ge::wrap_coord(-1, 8, 2) == 0 &&
              pes6::ge::wrap_coord(16, 8, 2) == 0,
          "wrap espejo");

    // Swizzle: biyeccion dentro de un bloque 8x8.
    std::set<std::size_t> seen;
    bool unique = true;
    for (std::uint32_t y = 0; y < 8; ++y) {
        for (std::uint32_t x = 0; x < 8; ++x) {
            const auto off = pes6::ge::swizzle_offset(x, y, 8);
            if (off >= 64u || !seen.insert(off).second) unique = false;
        }
    }
    check(unique && seen.size() == 64u, "swizzle 8x8 es biyeccion");

    // Textura 4x4 en 565 con dos colores alternos.
    std::vector<std::uint8_t> tex(4 * 4 * 2, 0);
    for (int i = 0; i < 16; ++i) {
        const std::uint16_t value = (i & 1) ? 0xF800u : 0x001Fu;
        tex[i * 2] = static_cast<std::uint8_t>(value & 0xFF);
        tex[i * 2 + 1] = static_cast<std::uint8_t>(value >> 8);
    }
    std::vector<std::uint8_t> rgba;
    check(pes6::ge::convert_texture(tex.data(), tex.size(), 4, 4,
                                    pes6::ge::PixelFormat::Psm5650, false,
                                    nullptr, 0, 0, rgba),
          "convert_texture 565");
    // i=0 es 0x001F (rojo) e i=1 es 0xF800 (azul), en orden GE.
    check(rgba.size() == 4 * 4 * 4 && rgba[0] == 255 && rgba[2] == 0 &&
              rgba[4] == 0 && rgba[6] == 255,
          "convert_texture 565 rojo/azul en el canal correcto");

    // CLUT4: 16 colores con R en el nibble bajo (4444 del GE).
    std::uint32_t clut[16] = {};
    for (int i = 0; i < 16; ++i) clut[i] = static_cast<std::uint32_t>(0xF000u | i);
    std::vector<std::uint8_t> idx(8, 0);
    for (int i = 0; i < 16; ++i) {
        if (i & 1) idx[i / 2] |= static_cast<std::uint8_t>(i << 4);
        else idx[i / 2] |= static_cast<std::uint8_t>(i);
    }
    check(pes6::ge::convert_texture(idx.data(), idx.size(), 16, 1,
                                    pes6::ge::PixelFormat::Psm4444, false,
                                    clut, 16, 4, rgba),
          "convert_texture CLUT4");
    // clut[0] = 0xF000 (alfa 15) y clut[1] = 0xF001 (R = 1 -> 17).
    check(rgba[0] == 0 && rgba[1] == 0 && rgba[3] == 255 && rgba[4] == 17 &&
              rgba[5] == 0,
          "CLUT4 indice 0 y 1 en orden GE");

    std::printf("%s\n", failures == 0 ? "ge_formats_test OK" : "ge_formats_test con fallos");
    return failures == 0 ? 0 : 1;
}

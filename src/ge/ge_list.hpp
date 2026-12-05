// Analisis de display lists del GE (fase G0: medir antes de renderizar).
//
// Una display list del PSP es una secuencia de palabras de 32 bits en RAM del
// guest; la mitad que nos interesa ahora es *que contiene*, no dibujarla. Estas
// funciones no asumen longitudes de comando: recorren palabra a palabra y
// clasifican, para que el histograma salga de datos reales del juego y no de una
// tabla copiada de otro proyecto.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>

namespace pes6::ge {

struct ListStats {
    std::uint32_t first = 0;      // primera palabra
    std::uint32_t last = 0;       // ultima palabra
    std::uint32_t words = 0;
    std::uint32_t zero_words = 0;
    std::uint32_t ram_pointers = 0;   // 0x08800000-0x0A000000
    std::uint32_t vram_pointers = 0;  // 0x04000000-0x04200000
    // Distribucion del byte alto: un comando del GE lleva su id ahi.
    std::array<std::uint32_t, 256> high_byte{};

    [[nodiscard]] std::string json(std::uint32_t length_bytes) const;
};

// Recorre `length` bytes de RAM del guest (little-endian) y acumula estadisticas.
ListStats scan(const std::uint8_t *data, std::size_t length);

// Vuelca la lista tal cual (palabras LE) y devuelve el numero de palabras.
// `dir` se crea si no existe; el nombre es list_NNNN.bin con el indice dado.
std::size_t dump_to_file(const std::uint8_t *data, std::size_t length,
                         const std::string &dir, unsigned index,
                         std::string *out_path);

// Longitud util de una lista: si `stall` cae dentro de [start, start+max_len)
// se usa stall-start (el juego suele pasar el final de la lista como stall);
// si no, un valor por defecto prudente.
std::size_t guess_length(std::uint32_t start, std::uint32_t stall,
                         std::size_t max_len = 0x10000u);

}  // namespace pes6::ge

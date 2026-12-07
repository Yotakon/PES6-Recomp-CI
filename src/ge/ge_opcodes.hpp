// Tabla de opcodes del GE: tamano y papel de cada comando.
//
// El tamano se ha medido con listas reales (PES6_GE_DUMP y oraculo PPSSPP):
// todas descomponen en comandos de UNA palabra con el opcode en el byte alto y
// un inmediato de 24 bits. El papel sale del codigo generado del juego y de las
// capturas; lo que no tiene evidencia queda como `Unknown` pero con tamano 1.
//
// La tabla es la unica fuente de nombres: ge_decode la usa para el histograma y
// el futuro renderer la usara para saber que registro toca cada comando.
#pragma once

#include <cstdint>

namespace pes6::ge {

enum class OpcodeRole {
    Control,   // fin, ret, llamada a sublista
    Address,   // parte de una direccion del guest/EDRAM
    Color,     // color empaquetado
    Float,     // valor float de 24 bits (parte alta de IEEE754)
    State,     // registro de estado del GE
    Data,      // carga util que no es estado (vertices/bloques)
    Unknown,
};

struct OpcodeInfo {
    const char *name = "cmd_unknown";
    std::uint8_t words = 1;   // palabras que ocupa el comando
    OpcodeRole role = OpcodeRole::Unknown;
    const char *evidence = "";
};

// Informacion del opcode (siempre valida, tambien para los no catalogados).
const OpcodeInfo &opcode_info(std::uint8_t opcode);

// Compatibilidad con ge_decode: nombre corto del opcode.
const char *opcode_name(std::uint8_t opcode);

}  // namespace pes6::ge

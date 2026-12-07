// Decodificador de display lists del GE (fase G1).
//
// Formato medido en las listas reales de PES 6 (EBOOT y oraculo PPSSPP):
// cada comando es UNA palabra de 32 bits con el opcode en el byte alto y un
// inmediato de 24 bits. No hay comandos de longitud variable en las listas del
// juego: las tres capturas (reset de 222 palabras, lista de 58 y sublista de 8)
// se descomponen hasta el terminador 0x0C sin sobrar ni faltar palabras.
//
//   opcode = palabra >> 24        inmediato = palabra & 0x00FFFFFF
//   0x0C FINISH (fin de lista), 0x0D END (fin + interrupcion)
//
// La semantica registro a registro se anade en ge_state; aqui solo se separa el
// flujo de comandos con los datos del propio juego.
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace pes6::ge {

struct Command {
    std::uint8_t opcode = 0;
    std::uint32_t imm = 0;
    std::uint32_t raw = 0;
    std::size_t index = 0;  // posicion dentro de la lista
};

enum class Termination { None, Finish, End };

struct DecodedList {
    std::vector<Command> commands;
    Termination termination = Termination::None;
    std::size_t words_read = 0;    // palabras consumidas hasta el terminador
    std::size_t words_given = 0;   // palabras disponibles
    bool truncated = false;        // se acabo el buffer sin terminador
};

// Decodifica `length` bytes de RAM del guest (little-endian).
DecodedList decode(const std::uint8_t *data, std::size_t length);

// Histograma de opcodes y numero de comandos, en JSON de una linea.
std::string histogram_json(const DecodedList &list);

// Nombre legible de un opcode conocido; "cmd_XX" si no hay nombre aun. Los
// nombres se van fijando con la evidencia de las capturas, no de otra tabla.
const char *opcode_name(std::uint8_t opcode);

}  // namespace pes6::ge

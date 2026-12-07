#!/usr/bin/env python3
"""Escribe un ELF32 MIPS minimo para probar el cargador sin datos del juego.

Uso: fixture_elf.py salida.elf [base_hex]
Genera un PT_LOAD con 4 instrucciones (`addiu sp,sp,-16; jr $ra; nop; nop`) y
entry en la base. Pensado para CI y pruebas del cargador.
"""
import struct
import sys

BASE = 0x08804000
CODE = [0x27BDFFF0, 0x03E00008, 0x00000000, 0x00000000]


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else "fixture.elf"
    base = int(sys.argv[2], 0) if len(sys.argv) > 2 else BASE
    code = b"".join(struct.pack("<I", w) for w in CODE)

    ehdr_size, phdr_size = 52, 32
    phoff = ehdr_size
    code_off = phoff + phdr_size
    entry = base

    ehdr = struct.pack(
        "<16sHHIIIIIHHHHHH",
        b"\x7fELF\x01\x01\x01" + b"\0" * 9,
        2, 8, 1, entry, phoff, 0, 0x10000000, ehdr_size, phdr_size, 1, 40, 0, 0)
    phdr = struct.pack("<IIIIIIII", 1, code_off, base, base, len(code),
                       len(code), 7, 4)
    with open(out, "wb") as fh:
        fh.write(ehdr + phdr + code)
    print(f"{out}: entry 0x{entry:08X}, {len(code)} B de codigo")


if __name__ == "__main__":
    main()

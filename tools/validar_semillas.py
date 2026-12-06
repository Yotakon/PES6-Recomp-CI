#!/usr/bin/env python3
"""Valida semillas del ciclo y las anade al CSV.

Uso: validar_semillas.py ELF seeds.csv misses.csv descartadas.txt

Lee los `pc` de misses.csv, descarta los ya conocidos o descartados, comprueba
que esten alineados, dentro de .text y que la palabra decodifique (capstone si
esta disponible) y escribe las validas en seeds.csv. Imprime cuantas anadio.
"""
import csv
import struct
import sys

TEXT_FALLBACK = (0x08804000, 0x08998A0C)


def text_range(elf_path):
    try:
        d = open(elf_path, "rb").read()
        shoff, = struct.unpack_from("<I", d, 32)
        shnum, = struct.unpack_from("<H", d, 48)
        shstrndx, = struct.unpack_from("<H", d, 50)
        shs = [struct.unpack_from("<IIIIIIIIII", d, shoff + i * 40) for i in range(shnum)]
        s = shs[shstrndx]
        names = d[s[4]:s[4] + s[5]]
        for sh in shs:
            end = names.find(b"\0", sh[0])
            if names[sh[0]:end] == b".text":
                return sh[3], sh[3] + sh[5], d, sh[4]
    except Exception:
        pass
    return TEXT_FALLBACK[0], TEXT_FALLBACK[1], None, 0


def main():
    if len(sys.argv) != 5:
        print(__doc__.strip().splitlines()[-1])
        return 2
    elf, seeds_csv, misses_csv, descartadas = sys.argv[1:5]
    lo, hi, data, off = text_range(elf)

    seeds = {l.strip() for l in open(seeds_csv) if l.strip()}
    try:
        desc = {l.strip() for l in open(descartadas) if l.strip()}
    except FileNotFoundError:
        desc = set()

    md = None
    try:
        from capstone import Cs, CS_ARCH_MIPS, CS_MODE_MIPS32, CS_MODE_LITTLE_ENDIAN
        md = Cs(CS_ARCH_MIPS, CS_MODE_MIPS32 + CS_MODE_LITTLE_ENDIAN)
    except ImportError:
        pass

    nuevos = []
    try:
        filas = list(csv.DictReader(open(misses_csv)))
    except FileNotFoundError:
        filas = []
    for r in filas:
        pc = r.get("pc", "")
        if pc in ("", "0x00000000") or pc in seeds or pc in desc:
            continue
        try:
            addr = int(pc, 0)
        except ValueError:
            continue
        if addr % 4 or not (lo <= addr < hi):
            continue
        if md is not None and data is not None:
            pos = off + (addr - lo)
            if not list(md.disasm(data[pos:pos + 4], addr, 1)):
                continue
        if pc in nuevos:
            continue
        nuevos.append(pc)

    if nuevos:
        with open(seeds_csv, "a") as fh:
            for pc in nuevos:
                fh.write(pc + "\n")
    print(len(nuevos))
    return 0


if __name__ == "__main__":
    sys.exit(main())

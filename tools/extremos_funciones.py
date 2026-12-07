#!/usr/bin/env python3
"""Extiende funciones al ultimo bloque alcanzable (incluye delay slots).

`psp_analyze` cuenta instrucciones alcanzables pero **no** cuenta los delay
slots, asi que `instrucciones * 4` se queda corto: el generador recibe un
tamano que termina k instrucciones antes del final real de cada funcion. Con
k control de flujo por funcion, el AOT trunca el epilogo y cualquier retorno
de import (`pc = ra` tras un `jal`) cae fuera de la funcion registrada:

    sub_089943DC: 43 instrucciones -> 0x89 bytes
    final real:   53 instrucciones -> 0xD4 bytes (delay slots incluidos)
    primer fallo: "No recompiled function registered at 0x0899448C"

Este modulo calcula el extremo real: recorre el flujo desde la entrada
(ramas, saltos, llamadas y delay slots) y devuelve el mayor `pc` alcanzable.
El generador ya lee el delay slot con `memory.load32(pc+4)` y avanza de 8 en
8, asi que el tamano debe cubrir hasta `mayor_pc + 4`.

Uso como modulo (lo usan preparar_csv_aot.py y resume_stubs.py):

    from extremos_funciones import load_text, extents
    base, text = load_text("assets/pes6_EBOOT.ELF")
    limites = extents(base, text, [0x089943DC])

Uso directo:

    tools/extremos_funciones.py ELF funciones.csv [--stats]
"""
import csv
import struct
import sys

from capstone import Cs, CS_ARCH_MIPS, CS_MODE_MIPS32, CS_MODE_LITTLE_ENDIAN

CTRL = {"b", "beq", "bne", "beqz", "bnez", "blez", "bgez", "bltz", "bgtz",
        "beql", "bnel", "blezl", "bgezl", "bltzl", "bgtzl",
        "bltzal", "bgezal", "bltzall", "bgezall"}
CALL = {"jal", "jalr", "jalx", "bal"}
JUMPS = {"j"}


class Texto:
    """Seccion .text + decodificador cacheado."""

    def __init__(self, base, text):
        self.base = base
        self.text = text
        self._md = Cs(CS_ARCH_MIPS, CS_MODE_MIPS32 + CS_MODE_LITTLE_ENDIAN)
        self._cache = {}

    def contains(self, addr):
        return self.base <= addr < self.base + len(self.text)

    def decode(self, addr):
        """Devuelve (mnemonico, destino_o_None) o None si no se decodifica."""
        hit = self._cache.get(addr)
        if hit is not None or addr in self._cache:
            return hit
        result = None
        if self.contains(addr):
            off = addr - self.base
            data = self.text[off:off + 4]
            if len(data) == 4:
                ins = next(self._md.disasm(data, addr), None)
                if ins is not None:
                    result = (ins.mnemonic, ins.op_str)
        self._cache[addr] = result
        return result


def load_text(elf_path):
    """Devuelve (direccion_virtual, bytes) de la seccion .text."""
    data = open(elf_path, "rb").read()
    (shoff,) = struct.unpack_from("<I", data, 32)
    (shnum,) = struct.unpack_from("<H", data, 48)
    (shstrndx,) = struct.unpack_from("<H", data, 50)
    shs = [struct.unpack_from("<IIIIIIIIII", data, shoff + i * 40)
           for i in range(shnum)]
    sstr = shs[shstrndx]
    names = data[sstr[4]:sstr[4] + sstr[5]]

    def nm(off):
        end = names.find(b"\0", off)
        return names[off:end].decode("latin1")

    for s in shs:
        if nm(s[0]) == ".text":
            return s[3], data[s[4]:s[4] + s[5]]
    raise SystemExit(f"{elf_path}: sin seccion .text")


def _target(op_str):
    """Ultimo operando como direccion (destino de rama/salto)."""
    try:
        return int(op_str.split(",")[-1].strip(), 0)
    except ValueError:
        return None


def extent(texto, start, limit, seeds=frozenset()):
    """Mayor pc alcanzable desde `start` sin pasar de `limit` ni de `seeds`."""
    seen = set()
    pending = [start]
    while pending:
        pc = pending.pop()
        while pc < limit and texto.contains(pc):
            if pc in seen or (pc != start and pc in seeds):
                break
            decoded = texto.decode(pc)
            if decoded is None:
                break
            mnemonic, op_str = decoded
            seen.add(pc)
            if mnemonic in CTRL:
                tgt = _target(op_str)
                if tgt is not None and start <= tgt < limit:
                    pending.append(tgt)
                pending.append(pc + 8)
                break
            if mnemonic in JUMPS:
                tgt = _target(op_str)
                if tgt is not None and start <= tgt < limit:
                    pending.append(tgt)
                break
            if mnemonic in CALL:
                pending.append(pc + 8)
                break
            if mnemonic == "jr":
                break
            pc += 4
    return max(seen) if seen else start


def extents(base, text, starts, seeds=None):
    """Tamano exacto (bytes) de cada funcion, en el orden de entrada.

    `seeds` es el conjunto de entradas conocidas: el recorrido se detiene al
    llegar a otra, igual que `analyze_function` de PSPRecomp.
    """
    texto = Texto(base, text)
    ordered = sorted(set(starts))
    known = frozenset(seeds) if seeds is not None else frozenset(ordered)
    next_start = {}
    for index, start in enumerate(ordered):
        next_start[start] = ordered[index + 1] if index + 1 < len(ordered) else base + len(text)
    sizes = {}
    for start in ordered:
        last = extent(texto, start, next_start[start], known)
        sizes[start] = max(4, last - start + 4)
    return sizes


def main():
    if len(sys.argv) < 3:
        print(__doc__.strip().splitlines()[-1])
        return 2
    elf_path, csv_path = sys.argv[1:3]
    base, text = load_text(elf_path)
    with open(csv_path, newline="") as fh:
        rows = list(csv.DictReader(fh))
    starts = [int(r["address"], 0) for r in rows]
    sizes = extents(base, text, starts)
    changed = 0
    for row in rows:
        address = int(row["address"], 0)
        old = int(row.get("instructions", "0"), 0) * 4
        new = sizes[address]
        if "instructions" in row:
            last = base + len(text)
            changed += new != old and old > 0
        print(f"{row['name']} 0x{address:08X} {old} -> {new} B")
    print(f"funciones: {len(rows)}  con tamano distinto: {changed}")
    return 0


if __name__ == "__main__":
    sys.exit(main())

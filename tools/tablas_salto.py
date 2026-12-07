#!/usr/bin/env python3
"""Resuelve tablas de salto (`jr $reg` != $ra) del .text y propone semillas.

Uso: tablas_salto.py ELF [--semillas pes6_semillas_auto.csv] [-o nuevas.csv]

Simula hacia delante una ventana de instrucciones antes de cada `jr`:
lui/addiu/ori/move/addu/sll con constantes y un indice simbolico. Si el registro
del `jr` viene de `lw` sobre `base + indice*4`, lee la tabla. El numero de
entradas sale de un `sltiu` previo o, si no hay, del tramo contiguo de
punteros validos a .text. Escribe solo los destinos que faltan en las semillas.
"""
import argparse
import struct
import sys

WIN = 40


def load(path):
    d = open(path, "rb").read()
    phoff, = struct.unpack_from("<I", d, 28)
    phnum, = struct.unpack_from("<H", d, 44)
    phes, = struct.unpack_from("<H", d, 42)
    segs = []
    for i in range(phnum):
        t, off, va, pa, fs, ms, fl, al = struct.unpack_from("<IIIIIIII", d, phoff + i * phes)
        if t == 1 and fs:
            segs.append((off, va, fs))
    return d, segs


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("elf")
    ap.add_argument("--semillas")
    ap.add_argument("-o", "--out")
    a = ap.parse_args()
    d, segs = load(a.elf)
    off, va, fs = segs[0]
    lo, hi = va, va + fs

    def w(addr):
        for o, v, f in segs:
            if v <= addr < v + f:
                return struct.unpack_from("<I", d, o + addr - v)[0]
        return None

    known = set()
    if a.semillas:
        for line in open(a.semillas):
            s = line.strip()
            if s.startswith("0x"):
                known.add(int(s.split(",")[0], 16))

    found = {}
    unresolved = []
    for pc in range(lo, hi, 4):
        x = w(pc)
        if (x >> 26) or (x & 0x3F) != 8 or ((x >> 21) & 31) == 31 or (x & 0x1FFFC0):
            continue
        reg = (x >> 21) & 31
        regs = {0: ("c", 0)}
        bound = None
        for p in range(max(lo, pc - 4 * WIN), pc, 4):
            y = w(p)
            op = y >> 26
            rs, rt, rd = (y >> 21) & 31, (y >> 16) & 31, (y >> 11) & 31
            imm = y & 0xFFFF
            simm = imm - 0x10000 if imm & 0x8000 else imm
            g = lambda r: regs.get(r, ("u",))
            if op == 0x0F:
                regs[rt] = ("c", imm << 16)
            elif op in (0x09, 0x08):
                v = g(rs)
                regs[rt] = ("c", (v[1] + simm) & 0xFFFFFFFF) if v[0] == "c" else (
                    ("b", v[1] + simm) if v[0] == "b" else ("u",))
            elif op == 0x0D:
                v = g(rs)
                regs[rt] = ("c", v[1] | imm) if v[0] == "c" else ("u",)
            elif op == 0x0B:  # sltiu
                bound = imm
                regs[rt] = ("u",)
            elif op == 0 and (y & 0x3F) == 0 and rd:  # sll
                sh = (y >> 6) & 31
                v = g(rt)
                regs[rd] = ("s",) if (v[0] in ("u", "s") and sh in (1, 2, 3)) else ("u",)
            elif op == 0 and (y & 0x3F) in (0x21, 0x20) and rd:  # addu/add
                v1, v2 = g(rs), g(rt)
                if v1[0] == "c" and v2[0] in ("s", "u") and v1[1] >= lo:
                    regs[rd] = ("b", v1[1])
                elif v2[0] == "c" and v1[0] in ("s", "u") and v2[1] >= lo:
                    regs[rd] = ("b", v2[1])
                elif v1[0] == "c" and v2[0] == "c":
                    regs[rd] = ("c", (v1[1] + v2[1]) & 0xFFFFFFFF)
                else:
                    regs[rd] = ("u",)
            elif op == 0x23:  # lw
                v = g(rs)
                regs[rt] = ("L", v[1] + simm) if v[0] == "b" else ("u",)
            elif op in (0x04, 0x05, 0x06, 0x07, 0x14, 0x15, 0x16, 0x17, 0x01, 0x02, 0x03):
                pass
            elif op == 0 and (y & 0x3F) == 0x08:
                pass
            else:
                # cualquier otra escritura a rt/rd invalida el registro
                if op in (0x20, 0x21, 0x24, 0x25, 0x0C, 0x0A, 0x0E):
                    regs[rt] = ("u",)
                elif op == 0 and rd:
                    regs[rd] = ("u",)
        v = regs.get(reg, ("u",))
        if v[0] != "L":
            unresolved.append(pc)
            continue
        base = v[1]
        n = bound if bound and bound <= 512 else 256
        tg = []
        for i in range(n):
            t = w(base + 4 * i)
            if t is None or t % 4 or not (lo <= t < hi):
                if bound:
                    tg = []
                break
            tg.append(t)
        if not tg:
            unresolved.append(pc)
            continue
        found[pc] = (base, tg)

    nuevos = sorted({t for _, tg in found.values() for t in tg} - known)
    print(f"jr indirectos resueltos: {len(found)}, sin resolver: {len(unresolved)}")
    print(f"destinos nuevos (no estan en semillas): {len(nuevos)}")
    if a.out:
        with open(a.out, "w") as f:
            f.write("\n".join(f"0x{t:08X}" for t in nuevos) + ("\n" if nuevos else ""))
    return 0


if __name__ == "__main__":
    sys.exit(main())

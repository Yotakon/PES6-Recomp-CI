#!/usr/bin/env python3
"""Anade semillas que el analisis estatico no siembra: destino de `j` (thunks de
tabla de funciones) y prologos de hueco conocidos.

Uso: semillas_extra.py ELF funciones.csv [prologos_hueco.csv] -o salida.csv

Salida con el mismo esquema que psp_analyze mas `evidence`.
"""
import argparse
import csv
import struct
import sys

from capstone import Cs, CS_ARCH_MIPS, CS_MODE_MIPS32, CS_MODE_LITTLE_ENDIAN

TEXT_LO, TEXT_HI = 0x08804000, 0x08998A0C
COLS = ["name", "address", "instructions", "basic_blocks", "direct_calls",
        "indirect_call_sites", "unsupported", "truncated", "seed_source", "evidence"]


def load_text(path):
    d = open(path, "rb").read()
    (shoff,) = struct.unpack_from("<I", d, 32)
    (shnum,) = struct.unpack_from("<H", d, 48)
    (shstrndx,) = struct.unpack_from("<H", d, 50)
    shs = [struct.unpack_from("<IIIIIIIIII", d, shoff + i * 40) for i in range(shnum)]
    sstr = shs[shstrndx]
    names = d[sstr[4]:sstr[4] + sstr[5]]
    for s in shs:
        if names[s[0]:names.find(b"\0", s[0])] == b".text":
            return s[3], d[s[4]:s[4] + s[5]]
    raise SystemExit("sin .text")


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("elf")
    ap.add_argument("funciones")
    ap.add_argument("prologos", nargs="?")
    ap.add_argument("--misses", help="CSV de PES6_MISSES (pc,last,ra,sp)")
    ap.add_argument("--ventana", help="lo:hi; siembra entradas tras jr/j en ese rango")
    ap.add_argument("-o", "--out", required=True)
    a = ap.parse_args()

    base, text = load_text(a.elf)
    md = Cs(CS_ARCH_MIPS, CS_MODE_MIPS32 + CS_MODE_LITTLE_ENDIAN)

    def decode(pc, limit=1024):
        """Tamano de la funcion en instrucciones hasta jr/j/terminador."""
        n = 0
        while n < limit and pc + 4 <= base + len(text):
            off = pc - base
            got = list(md.disasm(text[off:off + 4], pc, 1))
            if not got:
                # Instruccion Allegrex que capstone no conoce (p. ej. `max`,
                # 0x02C2102C): cuenta como una instruccion y sigue.
                n += 1
                pc += 4
                continue
            m = got[0].mnemonic
            n += 1
            if m in ("jr", "j"):
                n += 1  # delay slot
                break
            pc += 4
        return n

    def word(pc):
        return struct.unpack_from("<I", text, pc - base)[0]

    rows = list(csv.DictReader(open(a.funciones)))
    known = {int(r["address"], 0) for r in rows}
    out = {int(r["address"], 0): r for r in rows}
    added = []

    def add(addr, why):
        if addr in known or not (TEXT_LO <= addr < TEXT_HI) or addr % 4:
            return
        ins = decode(addr)
        if ins < 1:
            return
        known.add(addr)
        rec = {"name": f"sub_{addr:08X}", "address": f"0x{addr:08X}",
               "instructions": str(ins), "basic_blocks": "1",
               "direct_calls": "0", "indirect_call_sites": "0",
               "unsupported": "0", "truncated": "false",
               "seed_source": "extra", "evidence": why}
        out[addr] = rec
        added.append(rec)

    # destinos de `j` en .text (thunks usados como punteros de funcion)
    for pc in range(TEXT_LO, TEXT_HI, 4):
        try:
            w = word(pc)
        except struct.error:
            break
        if (w >> 26) == 2:
            tgt = ((pc + 4) & 0xF0000000) | ((w & 0x03FFFFFF) << 2)
            add(tgt, "j_thunk")

    # prologos de hueco ya analizados
    if a.prologos:
        for r in csv.DictReader(open(a.prologos)):
            add(int(r["address"], 0), r.get("evidence") or "prologo_hueco")

    if a.ventana:
        lo_s, hi_s = a.ventana.split(":")
        lo, hi = int(lo_s, 0), int(hi_s, 0)
        for pc in range(lo, hi, 4):
            prev = pc - 8
            if prev < TEXT_LO:
                continue
            w = word(prev)
            if (w >> 26) == 2 or (w >> 26) == 0 and (w & 0x3F) == 8:
                add(pc, "ventana")

    if a.misses:
        for r in csv.DictReader(open(a.misses)):
            add(int(r["pc"], 0), "fallo_runtime")

    with open(a.out, "w", newline="") as fh:
        w = csv.DictWriter(fh, fieldnames=COLS, extrasaction="ignore")
        w.writeheader()
        for addr in sorted(out):
            rec = out[addr]
            rec.setdefault("evidence", "")
            w.writerow(rec)
    print(f"{a.out}: {len(out)} funciones ({len(added)} anadidas)")


if __name__ == "__main__":
    sys.exit(main())

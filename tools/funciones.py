#!/usr/bin/env python3
"""Descubre funciones del ELF de PES 6 PSP y escribe un mapa JSON.

Semillas: entry, destinos de `jal`, punteros a .text en .data/.rodata y pares
`lui/addiu` que apuntan al codigo. Desde cada semilla se desensambla con
capstone hasta un terminador (`jr $ra`, `j`, `jr`), sin invadir otra funcion ya
conocida.

Uso:
  ./funciones.py EBOOT.ELF -o build/pes6/functions.json
  ./funciones.py EBOOT.ELF --stats
  ./funciones.py OVERLAY.ELF --prologos --stats

`--prologos` siembra ademas cada `addiu sp,sp,-N` (util en overlays y para
los 1.109 prologos que psp_analyze deja en huecos del ELF principal).

Salida JSON: [{addr, size, insns, term, reason}]
"""
import argparse
import json
import os
import struct
import sys

try:
    from capstone import Cs, CS_ARCH_MIPS, CS_MODE_MIPS32, CS_MODE_LITTLE_ENDIAN
except ImportError:
    sys.exit("falta capstone: pip install capstone")

from elf_info import Elf

MIPS_NOP = 0x00000000


def text_of(elf):
    s = elf.section(".text")
    return s["addr"], s["off"], s["size"]


def data_words(elf):
    """Punteros de 4 bytes dentro de .text encontrados en secciones de datos."""
    taddr, _, tsize = text_of(elf)
    lo, hi = taddr, taddr + tsize
    out = set()
    for sec in elf.sections():
        if sec["type"] != 1 or sec["name"] in (".text", ".sceStub.text"):
            continue
        if not (sec["name"].startswith(".data") or "rodata" in sec["name"]):
            continue
        raw = elf.d[sec["off"]:sec["off"] + sec["size"]]
        for i in range(0, len(raw) - 3, 4):
            w = struct.unpack_from("<I", raw, i)[0]
            if lo <= w < hi and w % 4 == 0:
                out.add(w)
    return out


def jal_targets(elf):
    taddr, off, tsize = text_of(elf)
    out = set()
    for a in range(0, tsize - 4, 4):
        ins = struct.unpack_from("<I", elf.d, off + a)[0]
        if (ins >> 26) == 3:  # jal
            tgt = ((taddr + a + 4) & 0xF0000000) | ((ins & 0x03FFFFFF) << 2)
            if taddr <= tgt < taddr + tsize:
                out.add(tgt)
    return out


def lui_addiu_targets(elf, limit=200000):
    """Pares lui/addiu consecutivos que dan una direccion de .text."""
    taddr, off, tsize = text_of(elf)
    lo, hi = taddr, taddr + tsize
    out = set()
    prev_lui = None
    for a in range(0, tsize - 8, 4):
        ins = struct.unpack_from("<I", elf.d, off + a)[0]
        op = ins >> 26
        if op == 0x0F:  # lui
            prev_lui = (ins & 0xFFFF) << 16
            continue
        if prev_lui is not None and op == 0x09:  # addiu
            imm = ins & 0xFFFF
            if imm & 0x8000:
                imm -= 0x10000
            val = (prev_lui + imm) & 0xFFFFFFFF
            if lo <= val < hi and val % 4 == 0:
                out.add(val)
                if len(out) > limit:
                    return out
        prev_lui = None
    return out


def prologue_targets(elf):
    """Prologos `addiu sp,sp,-N` alineados a 4 en .text."""
    taddr, off, tsize = text_of(elf)
    out = set()
    for a in range(0, tsize - 4, 4):
        ins = struct.unpack_from("<I", elf.d, off + a)[0]
        if (ins & 0xFFFF0000) == 0x27BD0000:
            imm = struct.unpack("<h", struct.pack("<H", ins & 0xFFFF))[0]
            if imm < 0:
                out.add(taddr + a)
    return out


def discover(elf, max_size=8192, prologos=False, usar_entry=True):
    taddr, off, tsize = text_of(elf)
    text = elf.d[off:off + tsize]
    end = taddr + tsize

    seeds = {}
    def add(a, why):
        if taddr <= a < end and a % 4 == 0 and a not in seeds:
            seeds[a] = why

    if usar_entry:
        add(elf.entry, "entry")
    for a in sorted(jal_targets(elf)):
        add(a, "jal")
    for a in sorted(data_words(elf)):
        add(a, "ptr")
    for a in sorted(lui_addiu_targets(elf)):
        add(a, "lui")
    if prologos:
        for a in sorted(prologue_targets(elf)):
            add(a, "prologo")

    md = Cs(CS_ARCH_MIPS, CS_MODE_MIPS32 + CS_MODE_LITTLE_ENDIAN)
    md.detail = False

    funcs = {}
    for start, why in sorted(seeds.items()):
        if start in funcs:
            continue
        pc = start
        insns = 0
        term = "end"
        while pc < end and insns * 4 < max_size:
            pos = pc - taddr
            if pos + 4 > len(text):
                term = "eof"
                break
            got = list(md.disasm(text[pos:pos + 4], pc, 1))
            if not got:
                term = "invalid"
                break
            ins = got[0]
            m, ops = ins.mnemonic, ins.op_str
            insns += 1
            if m == "jr" and ops.replace(" ", "") == "$ra":
                term = "ret"
                break
            if m == "j":
                term = "jmp"
                break
            if m == "jr":
                term = "jr"
                break
            pc += 4
            # no invadir el inicio de otra funcion semilla
            if pc in seeds and pc != start:
                term = "next"
                break
        funcs[start] = {"addr": start, "size": insns * 4, "insns": insns,
                        "term": term, "reason": why}
    return funcs, tsize


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("elf")
    ap.add_argument("-o", "--out", default="build/pes6/functions.json")
    ap.add_argument("--stats", action="store_true")
    ap.add_argument("--prologos", action="store_true",
                    help="siembra tambien los prologos addiu sp,sp,-N")
    a = ap.parse_args()

    e = Elf(a.elf)
    funcs, tsize = discover(e, prologos=a.prologos)
    flist = sorted(funcs.values(), key=lambda f: f["addr"])
    total = sum(f["size"] for f in flist)
    if not a.stats:
        os.makedirs(os.path.dirname(a.out) or ".", exist_ok=True)
        with open(a.out, "w") as fh:
            json.dump({"title": "ULES00476", "text": {"addr": e.section(".text")["addr"],
                       "size": tsize}, "functions": flist}, fh, indent=0)
    by = {}
    for f in flist:
        by[f["reason"]] = by.get(f["reason"], 0) + 1
    print(f"funciones {len(flist)}")
    print(f"bytes cubiertos {total} / {tsize} ({100.0*total/tsize:.1f}%)")
    print("por semilla: " + ", ".join(f"{k}={v}" for k, v in sorted(by.items())))
    if not a.stats:
        print("escrito " + a.out)


if __name__ == "__main__":
    sys.exit(main())

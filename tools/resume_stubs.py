#!/usr/bin/env python3
"""Genera trampolines para reanudar dentro de una funcion traducida.

El AOT en modo manual solo registra el inicio de cada funcion. Cuando una
llamada a un import HLE vuelve al dispatcher con `pc = ra` (un bloque interno),
hace falta una entrada en esa direccion. Este generador emite, por cada destino
de salto y cada retorno de `jal`/`jalr` dentro de una funcion, una funcion
`pes6_resume_XXXX` que entra en la variante `_entry` de su funcion.

Uso: resume_stubs.py ELF funciones.csv salida.cpp
"""
import csv
import struct
import sys

from capstone import Cs, CS_ARCH_MIPS, CS_MODE_MIPS32, CS_MODE_LITTLE_ENDIAN

CTRL = {"b", "beq", "bne", "beqz", "bnez", "blez", "bgez", "bltz", "bgtz",
        "beql", "bnel", "blezl", "bgezl", "bltzl", "bgtzl",
        "bltzal", "bgezal", "bltzall", "bgezall"}
CALL = {"jal", "jalr", "jalx", "bal"}


def load_text(elf_path):
    d = open(elf_path, "rb").read()
    (shoff,) = struct.unpack_from("<I", d, 32)
    (shnum,) = struct.unpack_from("<H", d, 48)
    (shstrndx,) = struct.unpack_from("<H", d, 50)
    shs = [struct.unpack_from("<IIIIIIIIII", d, shoff + i * 40) for i in range(shnum)]
    sstr = shs[shstrndx]
    names = d[sstr[4]:sstr[4] + sstr[5]]

    def nm(off):
        end = names.find(b"\0", off)
        return names[off:end].decode("latin1")

    for s in shs:
        if nm(s[0]) == ".text":
            return s[3], d[s[4]:s[4] + s[5]]
    raise SystemExit("sin .text")


def main():
    if len(sys.argv) != 4:
        print(__doc__.strip().splitlines()[-1])
        return 2
    elf_path, csv_path, out_path = sys.argv[1:4]
    base, text = load_text(elf_path)
    with open(csv_path, newline="") as fh:
        rows = list(csv.DictReader(fh))
    funcs = sorted((int(r["address"], 0), int(r["instructions"])) for r in rows)
    starts = {a for a, _ in funcs}

    md = Cs(CS_ARCH_MIPS, CS_MODE_MIPS32 + CS_MODE_LITTLE_ENDIAN)
    labels = {}  # addr -> funcion contenedora
    for addr, insns in funcs:
        end = addr + 4 * max(insns, 1)
        off = addr - base
        chunk = text[off:off + 4 * max(insns, 1)]
        for ins in md.disasm(chunk, addr):
            m = ins.mnemonic
            if m in CTRL:
                try:
                    tgt = int(ins.op_str.split(",")[-1].strip(), 0)
                except ValueError:
                    continue
                if addr < tgt < end and tgt not in starts:
                    labels[tgt] = addr
            elif m in CALL:
                tgt = ins.address + 8
                if addr < tgt < end and tgt not in starts:
                    labels[tgt] = addr

    decls, stubs, regs = [], [], []
    for label, func in sorted(labels.items()):
        name = f"pes6_resume_{label:08X}"
        decls.append(f"void sub_{func:08X}_entry(Runtime &, AllegrexContext &, "
                     f"std::uint16_t, GuestMemory::AotFastView &);")
        stubs.append(
            f"static void {name}(Runtime &rt, AllegrexContext &ctx) {{\n"
            f"    auto mem = rt.memory().aot_fast_view();\n"
            f"    sub_{func:08X}_entry(rt, ctx, 0u, mem);\n"
            f"}}")
        regs.append(f'    rt.register_function(0x{label:08X}u, {name}, "{name}");')

    text_out = ('#include "psprecomp/runtime.hpp"\n\nnamespace psprecomp {\n'
                + "\n".join(sorted(set(decls))) + "\n\n"
                + "\n\n".join(stubs)
                + "\n\nvoid register_pes6_resume(Runtime &rt) {\n"
                + "\n".join(regs) + "\n}\n}  // namespace psprecomp\n")
    with open(out_path, "w") as fh:
        fh.write(text_out)
    print(f"{out_path}: {len(labels)} puntos de reanudacion")
    return 0


if __name__ == "__main__":
    sys.exit(main())

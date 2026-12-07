#!/usr/bin/env python3
"""Genera trampolines para reanudar dentro de una funcion traducida.

El AOT en modo manual solo registra el inicio de cada funcion. Cuando una
llamada a un import HLE vuelve al dispatcher con `pc = ra` (un bloque interno),
hace falta una entrada en esa direccion. Este generador emite, por cada destino
de salto y cada retorno de `jal`/`jalr` dentro de una funcion, una funcion
`pes6_resume_XXXX` que entra en la variante `_entry` de su funcion.

El final de cada funcion se toma de `extremos_funciones` (mayor pc alcanzable),
no de `instructions*4`: psp_analyze no cuenta los delay slots, y con el conteo
bruto el retorno de un `jal` al final de la funcion quedaba fuera y el
dispatcher paraba con "No recompiled function registered at 0x...".

Uso: resume_stubs.py ELF funciones.csv salida.cpp [--seeds todas.csv]
"""
import argparse
import csv
import sys

from capstone import Cs, CS_ARCH_MIPS, CS_MODE_MIPS32, CS_MODE_LITTLE_ENDIAN

import bisect

from extremos_funciones import extents, load_text

CTRL = {"b", "beq", "bne", "beqz", "bnez", "blez", "bgez", "bltz", "bgtz",
        "beql", "bnel", "blezl", "bgezl", "bltzl", "bgtzl",
        "bltzal", "bgezal", "bltzall", "bgezall"}
CALL = {"jal", "jalr", "jalx", "bal"}


def read_seeds(path):
    if not path:
        return frozenset()
    with open(path, newline="") as fh:
        return frozenset(int(row["address"], 0) for row in csv.DictReader(fh))


def main():
    ap = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    ap.add_argument("elf")
    ap.add_argument("funciones")
    ap.add_argument("salida")
    ap.add_argument("--seeds",
                    help="CSV con todas las entradas conocidas (incluye huecos)")
    args = ap.parse_args()
    elf_path, csv_path, out_path = args.elf, args.funciones, args.salida
    base, text = load_text(elf_path)
    with open(csv_path, newline="") as fh:
        rows = list(csv.DictReader(fh))
    funcs = sorted((int(r["address"], 0), int(r["instructions"])) for r in rows)
    starts = {a for a, _ in funcs}
    sizes = extents(base, text, [a for a, _ in funcs], read_seeds(args.seeds))

    md = Cs(CS_ARCH_MIPS, CS_MODE_MIPS32 + CS_MODE_LITTLE_ENDIAN)
    labels = {}  # addr -> funcion contenedora
    ordered = [a for a, _ in funcs]

    def owner_of(target):
        """Funcion cuyo rango generado contiene `target` (la mas cercana)."""
        index = bisect.bisect_right(ordered, target) - 1
        if index >= 0:
            owner = ordered[index]
            if target < owner + sizes[owner]:
                return owner
        return None

    for addr, insns in funcs:
        # `sizes` ya incluye los delay slots. No usar `insns*4`: el conteo de
        # psp_analyze puede cubrir mas alla del ultimo `jr` y meter codigo de
        # la funcion siguiente (un salto cruzado acababa registrado en el
        # wrapper equivocado -> "invalid internal function entry").
        end = addr + sizes[addr]
        off = addr - base
        chunk = text[off:off + (end - addr)]
        # Decodificar palabra a palabra: capstone aborta el resto del bloque al
        # toparse con una instruccion Allegrex que no conoce.
        for pc in range(0, len(chunk), 4):
            got = list(md.disasm(chunk[pc:pc + 4], addr + pc, 1))
            if not got:
                continue
            ins = got[0]
            m = ins.mnemonic
            if m in CTRL:
                try:
                    tgt = int(ins.op_str.split(",")[-1].strip(), 0)
                except ValueError:
                    continue
            elif m in CALL:
                tgt = ins.address + 8
            else:
                continue
            if tgt == addr or tgt in starts:
                continue  # las entradas de funcion ya se registran aparte
            # Un salto puede caer en el bloque de otra funcion (epilogo
            # compartido): se registra en el wrapper que realmente lo contiene.
            owner = owner_of(tgt)
            if owner is not None:
                labels[tgt] = owner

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

#!/usr/bin/env python3
"""Compara dos display lists del GE ya volcadas (.bin, palabras LE).

Uso:
  ge_diff_lists.py A.bin B.bin [--max 40]

Decodifica con la regla confirmada (una palabra por comando, opcode en el byte
alto) y muestra:

  - opcodes solo en A / solo en B;
  - opcodes en ambos, con los inmediatos de cada lado y si coinciden;
  - resumen de terminacion y numero de comandos.

Sirve para asignar semantica con evidencia: si el port y el oraculo emiten el
mismo opcode y el inmediato cambia con la pantalla, es estado de dibujo; si
coincide siempre, es una constante del juego.
"""
import argparse
import struct
import sys

FINISH, END, RET, NOP = 0x0C, 0x0D, 0x0F, 0x00


def decode(path):
    data = open(path, "rb").read()
    words = list(struct.unpack("<%dI" % (len(data) // 4), data[: len(data) // 4 * 4]))
    commands, term = [], "none"
    for w in words:
        op = w >> 24
        if op in (FINISH, END):
            term = "finish" if op == FINISH else "end"
            break
        commands.append((op, w & 0xFFFFFF))
    return commands, term, len(words)


def fmt(cmds):
    out = []
    for op, imm in cmds:
        name = {0x00: "nop", 0x0F: "ret"}.get(op)
        out.append("%s=0x%06X" % (name or "cmd_%02X" % op, imm))
    return out


def main(argv=None):
    ap = argparse.ArgumentParser(description="Diff de dos listas GE.")
    ap.add_argument("a")
    ap.add_argument("b")
    ap.add_argument("--max", type=int, default=40, help="filas por seccion")
    args = ap.parse_args(argv)

    a, ta, wa = decode(args.a)
    b, tb, wb = decode(args.b)
    print("A %s: %d comandos (%d palabras) %s" % (args.a, len(a), wa, ta))
    print("B %s: %d comandos (%d palabras) %s" % (args.b, len(b), wb, tb))

    keys_a = {}
    for op, imm in a:
        keys_a.setdefault(op, []).append(imm)
    keys_b = {}
    for op, imm in b:
        keys_b.setdefault(op, []).append(imm)

    only_a = sorted(set(keys_a) - set(keys_b))
    only_b = sorted(set(keys_b) - set(keys_a))
    both = sorted(set(keys_a) & set(keys_b))
    print("\nsolo en A: " + (", ".join("cmd_%02X" % o for o in only_a) or "-"))
    print("solo en B: " + (", ".join("cmd_%02X" % o for o in only_b) or "-"))

    same = differ = 0
    print("\ncomunes (opcode: A vs B):")
    for op in both[: args.max]:
        va, vb = keys_a[op], keys_b[op]
        if va == vb:
            same += 1
            print("  cmd_%02X  igual   %s" % (op, ", ".join("0x%06X" % v for v in va)))
        else:
            differ += 1
            print("  cmd_%02X  distinto A=%s B=%s"
                  % (op, ", ".join("0x%06X" % v for v in va),
                     ", ".join("0x%06X" % v for v in vb)))
    if len(both) > args.max:
        rest = both[args.max:]
        for op in rest:
            if keys_a[op] == keys_b[op]:
                same += 1
            else:
                differ += 1
    print("\ncomunes con valor igual: %d, con valor distinto: %d" % (same, differ))
    return 0


if __name__ == "__main__":
    sys.exit(main())

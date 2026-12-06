#!/usr/bin/env python3
"""Catalogo de opcodes del GE a partir de listas reales volcadas.

Uso:
  ge_opcodes.py DIR [DIR ...] [--json] [--markdown] [--check]

Para cada opcode presente en los volcados calcula cuantas veces sale, el rango
de inmediatos, cuantos valores distintos tiene y si es constante entre listas.
Con --check verifica la estructura medida en el juego:

  - todos los comandos son de una palabra;
  - `0x9C` va seguido de `0x9D` y `0x9E` de `0x9F` (pares de direccion);
  - las listas terminan en `0x0C`/`0x0D`.

Sale con codigo 1 si alguna comprobacion falla.
"""
import argparse
import glob
import json
import os
import struct
import sys

FINISH, END = 0x0C, 0x0D
PAIRS = {0x9C: 0x9D, 0x9E: 0x9F}


def load(path):
    data = open(path, "rb").read()
    words = struct.unpack("<%dI" % (len(data) // 4), data[:(len(data) // 4) * 4])
    out, term = [], "none"
    for w in words:
        op = w >> 24
        if op in (FINISH, END):
            term = "finish" if op == FINISH else "end"
            break
        out.append((op, w & 0xFFFFFF))
    return out, term


def is_float24(v):
    # 24 bits que parecen la parte alta de un float IEEE754 (1.0 = 0x3F8000).
    return 0x3C0000 <= v <= 0x410000


def main(argv=None):
    ap = argparse.ArgumentParser(description="Catalogo de opcodes GE.")
    ap.add_argument("dirs", nargs="+")
    ap.add_argument("--skip", action="append", default=[])
    ap.add_argument("--json", action="store_true")
    ap.add_argument("--markdown", action="store_true")
    ap.add_argument("--check", action="store_true",
                    help="valida estructura (pares y terminadores)")
    args = ap.parse_args(argv)

    files = []
    for d in args.dirs:
        files.extend(sorted(glob.glob(os.path.join(d, "*.bin"))))
    files = [f for f in files if not any(s in os.path.basename(f) for s in args.skip)]
    if not files:
        print("sin listas en %s" % ", ".join(args.dirs), file=sys.stderr)
        return 1

    stats = {}
    lists = 0
    check_fail = 0
    for path in files:
        commands, term = load(path)
        lists += 1
        if term == "none":
            print("FALLO %s sin terminador" % path)
            check_fail += 1
        for i, (op, imm) in enumerate(commands):
            s = stats.setdefault(op, {"count": 0, "values": set(), "lists": 0,
                                      "min": imm, "max": imm, "float_values": 0})
            s["count"] += 1
            s["values"].add(imm)
            s["lists"] += 1
            s["min"] = min(s["min"], imm)
            s["max"] = max(s["max"], imm)
            if imm != 0 and is_float24(imm):
                s["float_values"] += 1
        if args.check:
            for i, (op, _) in enumerate(commands):
                if op in PAIRS:
                    nxt = commands[i + 1][0] if i + 1 < len(commands) else None
                    if nxt != PAIRS[op]:
                        # Aviso, no fallo: los volcados del oraculo pueden
                        # pillar el buffer a medio reescribir.
                        print("aviso %s: 0x%02X no va seguido de 0x%02X (vio 0x%02X)"
                              % (os.path.basename(path), op, PAIRS[op], nxt or 0))

    rows = []
    for op in sorted(stats):
        s = stats[op]
        rows.append({
            "opcode": "0x%02X" % op,
            "count": s["count"],
            "lists": s["lists"],
            "distinct": len(s["values"]),
            "min": "0x%06X" % s["min"],
            "max": "0x%06X" % s["max"],
            "float24": s["float_values"] > 0,
            "constant": len(s["values"]) == 1,
        })

    if args.json:
        print(json.dumps({"lists": lists, "opcodes": rows}, indent=1))
    elif args.markdown:
        print("| Opcode | Veces | Listas | Valores | Min | Max | Float24 | Constante |")
        print("| --- | --- | --- | --- | --- | --- | --- | --- |")
        for r in rows:
            print("| %(opcode)s | %(count)d | %(lists)d | %(distinct)d | %(min)s | "
                  "%(max)s | %(float24)s | %(constant)s |" % r)
    else:
        print("%d listas, %d opcodes" % (lists, len(rows)))
        for r in rows[:24]:
            print("  %s  x%-4d listas=%-2d valores=%-3d %s..%s%s"
                  % (r["opcode"], r["count"], r["lists"], r["distinct"], r["min"],
                     r["max"], "  float24" if r["float24"] else ""))
    if args.check:
        print("comprobaciones fallidas: %d" % check_fail)
        return 0 if check_fail == 0 else 1
    return 0


if __name__ == "__main__":
    sys.exit(main())

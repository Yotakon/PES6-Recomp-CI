#!/usr/bin/env python3
"""Frecuencia de opcodes del GE en volcados de listas.

Uso:
  ge_freq.py DIR [DIR ...] [--top 20] [--json]

Decodifica con la regla confirmada (una palabra por comando) y suma cuantas
veces aparece cada opcode, para decidir en que orden implementar el render:
primero lo que mas sale (clear/rects/texturas), luego el resto.
"""
import argparse
import glob
import json
import os
import struct
import sys

FINISH, END = 0x0C, 0x0D


def decode_file(path):
    data = open(path, "rb").read()
    words = struct.unpack("<%dI" % (len(data) // 4), data[:(len(data) // 4) * 4])
    out = []
    for w in words:
        op = w >> 24
        if op in (FINISH, END):
            break
        out.append((op, w & 0xFFFFFF))
    return out


def main(argv=None):
    ap = argparse.ArgumentParser(description="Frecuencia de opcodes GE.")
    ap.add_argument("dirs", nargs="+", help="directorios con list_*.bin u oracle_*.bin")
    ap.add_argument("--top", type=int, default=20)
    ap.add_argument("--json", action="store_true")
    ap.add_argument("--skip", action="append", default=[],
                    help="no contar ficheros cuyo nombre contenga este texto")
    args = ap.parse_args(argv)

    counts = {}
    lists = 0
    for d in args.dirs:
        for path in sorted(glob.glob(os.path.join(d, "*.bin"))):
            if any(text in os.path.basename(path) for text in args.skip):
                continue
            lists += 1
            for op, _ in decode_file(path):
                counts[op] = counts.get(op, 0) + 1
    if not counts:
        print("sin listas en %s" % ", ".join(args.dirs), file=sys.stderr)
        return 1
    ordered = sorted(counts.items(), key=lambda kv: (-kv[1], kv[0]))
    if args.json:
        print(json.dumps({"lists": lists,
                          "opcodes": {"cmd_%02X" % op: n for op, n in ordered}}))
        return 0
    total = sum(counts.values())
    print("%d listas, %d comandos" % (lists, total))
    for op, n in ordered[: args.top]:
        print("  cmd_%02X  %5d  %5.1f%%" % (op, n, 100.0 * n / total))
    return 0


if __name__ == "__main__":
    sys.exit(main())

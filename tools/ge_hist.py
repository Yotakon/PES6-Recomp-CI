#!/usr/bin/env python3
"""Analiza los volcados de display lists del GE (PES6_GE_DUMP=dir).

Lee list_*.bin (palabras de 32 bits little-endian) y muestra, por lista:
  - palabras totales, ceros y punteros a RAM (0x088..) y VRAM (0x040..)
  - histograma del byte alto de cada palabra (el id de comando del GE)
  - primeras palabras en hexa

Uso:
  ge_hist.py DIR [--words N] [--json]
  ge_hist.py FICHERO.bin --words 16
  ge_hist.py --selftest

El formato es el que deja profiles/pes6/host/ge_hle.cpp; la herramienta no
interpreta todavia longitudes de comando, solo mide.
"""
import argparse
import glob
import json
import os
import struct
import sys
import tempfile

RAM = (0x08800000, 0x0A000000)
VRAM = (0x04000000, 0x04200000)


def read_words(path):
    data = open(path, "rb").read()
    n = len(data) // 4
    return list(struct.unpack("<%dI" % n, data[: n * 4]))


def stats(words):
    hi = {}
    zero = ram = vram = 0
    for w in words:
        hi[w >> 24] = hi.get(w >> 24, 0) + 1
        if w == 0:
            zero += 1
        elif RAM[0] <= w < RAM[1]:
            ram += 1
        elif VRAM[0] <= w < VRAM[1]:
            vram += 1
    return {
        "words": len(words),
        "zero": zero,
        "ram_ptrs": ram,
        "vram_ptrs": vram,
        "high_byte": dict(sorted(hi.items())),
        "first": words[0] if words else 0,
        "last": words[-1] if words else 0,
    }


def show(path, words, max_words, as_json, quiet=False):
    s = stats(words)
    s["file"] = os.path.basename(path)
    if as_json:
        print(json.dumps(s))
        return s
    if not quiet:
        print("%s: %d palabras (0x%X B), ceros %d, ptr RAM %d, ptr VRAM %d"
              % (s["file"], s["words"], s["words"] * 4, s["zero"],
                 s["ram_ptrs"], s["vram_ptrs"]))
        print("  primera 0x%08X  ultima 0x%08X" % (s["first"], s["last"]))
        top = sorted(s["high_byte"].items(), key=lambda kv: -kv[1])[:8]
        print("  byte alto: " + ", ".join("%02X:%d" % (k, v) for k, v in top))
        if max_words:
            print("  palabras: " + " ".join("%08X" % w for w in words[:max_words]))
    return s


def selftest():
    # Lista sintetica: puntero a RAM, puntero a VRAM, comando con byte alto 0x0C.
    words = [0x0C000000, 0x08804000, 0x04000000, 0x00000000, 0x12345678]
    with tempfile.NamedTemporaryFile(suffix=".bin", delete=False) as fh:
        fh.write(struct.pack("<5I", *words))
        path = fh.name
    try:
        s = show(path, read_words(path), 8, False)
        assert s["words"] == 5, s
        assert s["zero"] == 1, s
        assert s["ram_ptrs"] == 1 and s["vram_ptrs"] == 1, s
        assert s["high_byte"].get(0x0C) == 1 and s["high_byte"].get(0x12) == 1, s
        print("selftest OK")
    finally:
        os.unlink(path)
    return 0


def main(argv=None):
    ap = argparse.ArgumentParser(
        description="Histograma de volcados de display lists del GE (G0).")
    ap.add_argument("paths", nargs="*", help="directorio de list_*.bin o fichero .bin")
    ap.add_argument("--words", type=int, default=8, help="palabras a mostrar (0 = ninguna)")
    ap.add_argument("--json", action="store_true", help="salida JSON por lista")
    ap.add_argument("--selftest", action="store_true", help="prueba con una lista sintetica")
    args = ap.parse_args(argv)

    if args.selftest:
        return selftest()
    files = []
    for p in args.paths:
        if os.path.isdir(p):
            files.extend(sorted(glob.glob(os.path.join(p, "list_*.bin"))))
        elif os.path.isfile(p):
            files.append(p)
        else:
            print("no existe: %s" % p, file=sys.stderr)
            return 2
    if not files:
        print("sin list_*.bin que analizar (usa PES6_GE_DUMP=DIR al ejecutar el juego)",
              file=sys.stderr)
        return 1
    totals = {"words": 0, "zero": 0, "ram_ptrs": 0, "vram_ptrs": 0, "high_byte": {}}
    for path in files:
        s = show(path, read_words(path), args.words, args.json)
        for k in ("words", "zero", "ram_ptrs", "vram_ptrs"):
            totals[k] += s[k]
        for k, v in s["high_byte"].items():
            totals["high_byte"][k] = totals["high_byte"].get(k, 0) + v
    if len(files) > 1 and not args.json:
        top = sorted(totals["high_byte"].items(), key=lambda kv: -kv[1])[:12]
        print("\nTOTAL %d listas, %d palabras, ceros %d, ptr RAM %d, ptr VRAM %d"
              % (len(files), totals["words"], totals["zero"],
                 totals["ram_ptrs"], totals["vram_ptrs"]))
        print("  byte alto: " + ", ".join("%02X:%d" % (k, v) for k, v in top))
    return 0


if __name__ == "__main__":
    sys.exit(main())

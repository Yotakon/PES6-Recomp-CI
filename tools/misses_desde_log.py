#!/usr/bin/env python3
"""Resume las trazas [miss] de PES6Recomp_log.txt y propone semillas para el AOT.

Uso: misses_desde_log.py LOG [-o semillas.csv]

Por cada pc unico sin recompilar indica los overlays cuya ventana lo contiene
(las ventanas se solapan; el montaje real lo decide el log [seq]/over.afs) y si
ya es una funcion conocida de analysis/ovl/. La salida CSV (address,candidatos)
sirve de entrada a profiles/pes6/overlays/scripts/generar_aot.sh.
"""
import argparse
import csv
import re
import sys
from collections import Counter
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
MODULES = ROOT / "profiles/pes6/overlays/analysis/pes6_ovl_modules.csv"
TEXT_LO, TEXT_HI = 0x08804000, 0x08998A0C
PAT = re.compile(r"\[miss\] pc=0x([0-9A-Fa-f]{8}) ra=0x([0-9A-Fa-f]{8})")


def modulos():
    mods = []
    with open(MODULES, newline="") as f:
        for r in csv.DictReader(f):
            if r["tipo"] != "codigo":
                continue
            lo = int(r["load"], 16)
            mods.append((r["overlay"], lo, lo + int(r["texto"])))
    return mods


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("log")
    ap.add_argument("-o", "--out")
    a = ap.parse_args()
    mods = modulos()
    cnt, ra = Counter(), {}
    for line in open(a.log, errors="replace"):
        m = PAT.search(line)
        if m and int(m.group(1), 16) != 0:
            pc = int(m.group(1), 16)
            cnt[pc] += 1
            ra.setdefault(pc, int(m.group(2), 16))
    if not cnt:
        print("sin [miss] (distintos de pc=0) en el log")
        return 0
    rows = []
    for pc, n in sorted(cnt.items()):
        if TEXT_LO <= pc < TEXT_HI:
            where = "EBOOT.text"
        else:
            c = [n_ for n_, lo, hi in mods if lo <= pc < hi]
            where = "|".join(c) if c else "fuera de toda ventana"
        rows.append((f"0x{pc:08X}", n, f"0x{ra[pc]:08X}", where))
        print(f"0x{pc:08X} x{n:<4} ra=0x{ra[pc]:08X}  {where}")
    if a.out:
        with open(a.out, "w", newline="") as f:
            w = csv.writer(f)
            w.writerow(["address", "veces", "ra", "candidatos"])
            w.writerows(rows)
    return 0


if __name__ == "__main__":
    sys.exit(main())

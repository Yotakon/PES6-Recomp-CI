#!/usr/bin/env python3
"""Extrae la tabla NID -> nombre de las tablas HLE de PPSSPP (Core/HLE/*.cpp).

Uso:
  tools/nids_ppsspp.py RUTA/ppsspp/Core/HLE profiles/pes6/analysis/psp_nids_ppsspp.csv

Salida: `library,nid,name`. Sirve para nombrar los imports del juego y para
comprobar que cada NID del HLE corresponde a la funcion que se pretende.
"""
import csv
import glob
import re
import sys

ENT = re.compile(r'\{\s*0[xX]([0-9A-Fa-f]{8})\s*,[^\n]*?,\s*"(\w+)"')
ARR = re.compile(r'const\s+HLEFunction\s+(\w+)\s*\[\]\s*=\s*\{(.*?)\n\};', re.S)
REG = re.compile(r'Register(?:Module|ModuleWithFlags)\(\s*"(\w+)"[^;]*?,\s*(\w+)\s*\)', re.S)


def main():
    if len(sys.argv) != 3:
        print(__doc__.strip().splitlines()[-4])
        return 2
    root, out = sys.argv[1], sys.argv[2]
    rows = []
    for path in sorted(glob.glob(root + "/*.cpp")):
        text = open(path, errors="ignore").read()
        mods = {}
        for m in REG.finditer(text):
            mods.setdefault(m.group(2), m.group(1))
        for m in ARR.finditer(text):
            lib = mods.get(m.group(1), m.group(1))
            for e in ENT.finditer(m.group(2)):
                rows.append((lib, "0x" + e.group(1).upper(), e.group(2)))
    rows = sorted(set(rows))
    with open(out, "w", newline="") as fh:
        w = csv.writer(fh, lineterminator="\n")
        w.writerow(["library", "nid", "name"])
        w.writerows(rows)
    print(f"{out}: {len(rows)} funciones")
    return 0


if __name__ == "__main__":
    sys.exit(main())

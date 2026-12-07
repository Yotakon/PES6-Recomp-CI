#!/usr/bin/env python3
"""Pone nombre a los NID de un PES6Recomp_log.txt.

Uso: tools/leer_log.py LOG [-o SALIDA]

Sustituye `lib::XXXXXXXX` (lineas [hle-ini], [hle-traza], [hle-cuentas]) por
`lib::sceNombre` usando profiles/pes6/analysis/psp_nids_ppsspp.csv.
"""
import argparse
import csv
import os
import re
import sys

AQUI = os.path.dirname(os.path.abspath(__file__))
CSV = os.path.join(AQUI, "..", "profiles", "pes6", "analysis", "psp_nids_ppsspp.csv")


def tabla():
    por_nid = {}
    with open(CSV, newline="") as fh:
        for r in csv.DictReader(fh):
            por_nid.setdefault(r["nid"].upper().replace("0X", ""), r["name"])
    return por_nid


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("log")
    ap.add_argument("-o", "--out")
    a = ap.parse_args()
    nombres = tabla()
    pat = re.compile(r"\b([A-Za-z_0-9]+)::([0-9A-F]{8})\b")
    out = open(a.out, "w") if a.out else sys.stdout
    for linea in open(a.log, errors="replace"):
        out.write(pat.sub(lambda m: f"{m.group(1)}::{nombres.get(m.group(2), m.group(2))}", linea))
    return 0


if __name__ == "__main__":
    sys.exit(main())

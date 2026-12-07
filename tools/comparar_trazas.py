#!/usr/bin/env python3
"""Compara las llamadas HLE de PPSSPP (referencia) con las del host propio.

Uso: tools/comparar_trazas.py REF_PPSSPP.log PES6Recomp_log.txt

- REF: salida de `PPSSPPHeadless -v --log` (ver tools/oraculo_trazas.sh).
- NUESTRO: log de la app; usa `[hle-cuentas]` (cobertura total) y `[hle-ini]`.

Imprime las funciones que PPSSPP llama y el host propio todavia no (o no llego
a llamar), con el numero de llamadas de la referencia, en orden de primera
aparicion en PPSSPP: ese orden es el camino que el juego sigue al arrancar.
"""
import csv
import os
import re
import sys

AQUI = os.path.dirname(os.path.abspath(__file__))
CSV = os.path.join(AQUI, "..", "profiles", "pes6", "analysis", "psp_nids_ppsspp.csv")
RE_REF = re.compile(r"\]: \S+ (?:-?[0-9A-Fa-f]+=)?(_?_?sce\w+)\(")
RE_NUESTRO = re.compile(r"\[hle-(?:cuentas|ini|traza)\][^\n]*?\b[A-Za-z_0-9]+::([0-9A-F]{8})\b(?: x(\d+))?")


def nombres():
    t = {}
    with open(CSV, newline="") as fh:
        for r in csv.DictReader(fh):
            t.setdefault(r["nid"].upper().replace("0X", ""), r["name"])
    return t


def main():
    if len(sys.argv) != 3:
        print(__doc__.strip())
        return 2
    ref, nuestro = sys.argv[1:]
    orden, cuenta_ref = [], {}
    for linea in open(ref, errors="replace"):
        m = RE_REF.search(linea)
        if m:
            n = m.group(1).lstrip("_")
            if n not in cuenta_ref:
                orden.append(n)
            cuenta_ref[n] = cuenta_ref.get(n, 0) + 1
    tabla = nombres()
    llamadas = {}
    for linea in open(nuestro, errors="replace"):
        m = RE_NUESTRO.search(linea)
        if m:
            n = tabla.get(m.group(1), m.group(1)).lstrip("_")
            llamadas[n] = llamadas.get(n, 0) + int(m.group(2) or 1)
    print(f"PPSSPP: {len(cuenta_ref)} funciones distintas | host propio: {len(llamadas)}")
    print("\nLlamadas por PPSSPP y no por el host propio (orden de primera aparicion):")
    for n in orden:
        if n not in llamadas:
            print(f"  {n:45s} x{cuenta_ref[n]}")
    return 0


if __name__ == "__main__":
    sys.exit(main())

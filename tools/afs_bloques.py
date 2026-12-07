#!/usr/bin/env python3
"""Lista y extrae entradas de los contenedores de bloques de PES 6 PSP
(0_text.afs, 0_sound.afs, e_text.afs, over.afs...).

Formato: tabla de pares u32 LE (bloque_inicio, n_bloques) al principio del
fichero, en unidades de 0x800 B; la tabla ocupa tabla[0].bloque * 0x800 bytes y
acaba en el primer par (0,0).

Uso:
  afs_bloques.py FICHERO --listar
  afs_bloques.py FICHERO --extraer N -o salida.bin      # una entrada
  afs_bloques.py FICHERO --extraer-todo DIR             # DIR/00000.bin ...
Los .bin extraidos mantienen el relleno hasta el bloque (0x800): un mod puede
usarlos como punto de partida; el VFS acepta cualquier tamano.
"""
import argparse
import os
import struct
import sys

BLOCK = 0x800


def leer_tabla(f):
    f.seek(0)
    first = struct.unpack("<I", f.read(4))[0]
    if first == 0 or first > 0x1000:
        raise SystemExit("tabla de bloques invalida (primer bloque %#x)" % first)
    f.seek(0)
    raw = f.read(first * BLOCK)
    entradas = []
    for off in range(0, len(raw) - 7, 8):
        a, b = struct.unpack_from("<II", raw, off)
        if a == 0 and b == 0:
            break
        entradas.append((a, b))
    return entradas


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("fichero")
    ap.add_argument("--listar", action="store_true")
    ap.add_argument("--extraer", type=int, metavar="N")
    ap.add_argument("--extraer-todo", metavar="DIR")
    ap.add_argument("-o", "--salida")
    a = ap.parse_args()
    size = os.path.getsize(a.fichero)
    with open(a.fichero, "rb") as f:
        tabla = leer_tabla(f)
        if a.listar or not (a.extraer is not None or a.extraer_todo):
            print("%s: %d entradas, %d bloques (%d B)" % (a.fichero, len(tabla), size // BLOCK, size))
            for i, (ini, n) in enumerate(tabla):
                print("%5d  bloque %7d  bloques %6d  offset 0x%09X  bytes %9d" % (i, ini, n, ini * BLOCK, n * BLOCK))
        if a.extraer is not None:
            ini, n = tabla[a.extraer]
            f.seek(ini * BLOCK)
            with open(a.salida or "%05d.bin" % a.extraer, "wb") as o:
                o.write(f.read(n * BLOCK))
        if a.extraer_todo:
            os.makedirs(a.extraer_todo, exist_ok=True)
            for i, (ini, n) in enumerate(tabla):
                f.seek(ini * BLOCK)
                with open(os.path.join(a.extraer_todo, "%05d.bin" % i), "wb") as o:
                    o.write(f.read(n * BLOCK))


if __name__ == "__main__":
    main()

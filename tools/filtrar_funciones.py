#!/usr/bin/env python3
"""Filtra el CSV de psp_analyze a funciones reales y totalmente soportadas.

Descarta:
  - direcciones fuera de .text (los punteros de .data generan falsos positivos
    en la zona de datos, hasta 0x089D6068);
  - funciones con instrucciones no soportadas por el lowers (VFPU pendiente).

.text va de 0x08804000 a 0x08998A0C (1.657.356 B). No se debe usar el final de
`.sceStub.text` (0x08998B9C): los 50 primeros stubs de import son `jr $ra` de
8 B y el registro de imports ya los sustituye.

Uso: filtrar_funciones.py entrada.csv salida.csv [texto_lo] [texto_hi]
"""
import csv
import sys


def main():
    if len(sys.argv) < 3:
        print(__doc__.strip().splitlines()[-1])
        return 2
    src, dst = sys.argv[1], sys.argv[2]
    lo = int(sys.argv[3], 0) if len(sys.argv) > 3 else 0x08804000
    hi = int(sys.argv[4], 0) if len(sys.argv) > 4 else 0x08998A0C

    with open(src, newline="") as fh:
        rows = list(csv.reader(fh))
    header, body = rows[0], rows[1:]
    col = {name: i for i, name in enumerate(header)}
    keep, outside, unsupported = [], 0, 0
    for row in body:
        addr = int(row[col["address"]], 0)
        if not (lo <= addr < hi):
            outside += 1
            continue
        if int(row[col["unsupported"]]) != 0:
            unsupported += 1
            continue
        keep.append(row)

    with open(dst, "w", newline="") as fh:
        w = csv.writer(fh)
        w.writerow(header)
        w.writerows(keep)
    print(f"{dst}: {len(keep)} funciones "
          f"(descartadas {outside} fuera de .text, {unsupported} con VFPU/no soportado)")
    return 0


if __name__ == "__main__":
    sys.exit(main())

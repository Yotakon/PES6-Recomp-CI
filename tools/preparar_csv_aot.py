#!/usr/bin/env python3
"""Convierte el CSV de psp_analyze al formato que espera `psp_recomp` manual.

`psp_recomp <ELF> <csv> <salida.cpp>` lee tres columnas posicionales:

    nombre, direccion, tamano_en_bytes (hex)

El CSV de `psp_analyze`/`report_functions_auto.csv` tiene como tercera columna
el numero de instrucciones (decimal), no el tamano. Pasarlo directamente hace
que el generador interprete "60" como 0x60 bytes (24 instrucciones) y trunque
cada funcion.

Ademas `psp_analyze` **no cuenta los delay slots**, asi que `instrucciones*4`
tambien se queda corto (4 B por cada rama/salto/llamada). Con el ELF se
recalcula el final real de cada funcion con `extremos_funciones`: el mayor pc
alcanzable mas su hueco, que es lo que necesita el generador contiguo.

Uso:
  tools/preparar_csv_aot.py ENTRADA.csv SALIDA.csv --elf assets/pes6_EBOOT.ELF
  tools/preparar_csv_aot.py ENTRADA.csv SALIDA.csv --elf ELF --seeds funciones.csv
  tools/preparar_csv_aot.py ENTRADA.csv SALIDA.csv --check

Salida: cabecera `name,address,size` y una fila por funcion unica.
"""
import argparse
import bisect
import csv
import sys

from extremos_funciones import extents, load_text


def read_rows(path):
    with open(path, newline="") as fh:
        reader = csv.DictReader(fh)
        if reader.fieldnames is None:
            raise SystemExit(f"{path}: CSV vacio")
        missing = {"name", "address", "instructions"} - set(reader.fieldnames)
        if missing:
            raise SystemExit(
                f"{path}: faltan columnas {', '.join(sorted(missing))}; "
                "se esperaba el CSV de psp_analyze"
            )
        return list(reader)


def read_seeds(path):
    if not path:
        return frozenset()
    with open(path, newline="") as fh:
        return frozenset(int(row["address"], 0) for row in csv.DictReader(fh))


def to_size(row):
    address = int(row["address"], 0)
    instructions = int(row["instructions"], 0)
    if instructions < 0:
        raise ValueError(f"instrucciones negativas en {row['address']}")
    return address, instructions, instructions * 4


def main():
    ap = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    ap.add_argument("entrada", help="CSV de psp_analyze (columna instructions)")
    ap.add_argument("salida", help="CSV intermedio para psp_recomp")
    ap.add_argument("--elf", help="ELF descifrado; recalcula el final real "
                    "(recomendado: instrucciones*4 trunca los delay slots)")
    ap.add_argument("--seeds", help="CSV con todas las entradas conocidas; el "
                    "recorrido se detiene al llegar a otra funcion")
    ap.add_argument("--extra", help="CSV con destinos de tabla (--tablas-csv); "
                    "extiende la funcion contenedora para que el bloque se "
                    "genere y exista su etiqueta")
    ap.add_argument("--check", action="store_true",
                    help="no escribe; valida y muestra un resumen")
    ap.add_argument("--stats", action="store_true",
                    help="muestra el reparto de tamanos")
    args = ap.parse_args()

    rows = read_rows(args.entrada)
    seeds = read_seeds(args.seeds)
    exact = None
    extended = 0
    if args.elf:
        base, text = load_text(args.elf)
        exact = extents(base, text, [int(r["address"], 0) for r in rows], seeds)
        if args.extra:
            ordered = sorted(exact)
            targets = sorted({int(r["target"], 0)
                              for r in csv.DictReader(open(args.extra))
                              if r.get("target")})
            for target in targets:
                if target in exact:
                    continue  # ya es inicio de funcion
                index = bisect.bisect_right(ordered, target) - 1
                if index < 0:
                    continue
                start = ordered[index]
                limit = (ordered[index + 1] if index + 1 < len(ordered)
                         else base + len(text))
                need = target - start + 4
                if target < limit and exact[start] < need <= limit - start:
                    exact[start] = need
                    extended += 1
    else:
        print("aviso: sin --elf se usa instrucciones*4 y se truncan los delay "
              "slots; pasa el ELF para el tamano exacto", file=sys.stderr)

    seen = set()
    out = []
    duplicates = 0
    rewritten = 0
    for row in rows:
        address, instructions, size = to_size(row)
        if exact is not None:
            new_size = exact[address]
            rewritten += new_size != size
            size = new_size
        if address in seen:
            duplicates += 1
            continue
        seen.add(address)
        out.append((row["name"], address, size, instructions))

    if not out:
        raise SystemExit("no hay funciones que escribir")

    sizes = [size for _, _, size, _ in out]
    instructions = [n for _, _, _, n in out]
    print(f"funciones: {len(out)}  duplicadas descartadas: {duplicates}")
    print(f"instrucciones: {sum(instructions)}  bytes: {sum(sizes)}")
    print(f"tamano: min {min(sizes)} B  max {max(sizes)} B  "
          f"medio {sum(sizes) // len(sizes)} B")
    if exact is not None:
        print(f"tamano corregido por delay slots: {rewritten} funciones")
        if extended:
            print(f"funciones extendidas por destinos de tabla: {extended}")
    if args.stats:
        buckets = {"<=64B": 0, "<=256B": 0, "<=1KiB": 0, ">1KiB": 0}
        for size in sizes:
            if size <= 64:
                buckets["<=64B"] += 1
            elif size <= 256:
                buckets["<=256B"] += 1
            elif size <= 1024:
                buckets["<=1KiB"] += 1
            else:
                buckets[">1KiB"] += 1
        print(" ".join(f"{k}={v}" for k, v in buckets.items()))

    if args.check:
        return 0

    with open(args.salida, "w", newline="") as fh:
        writer = csv.writer(fh)
        writer.writerow(["name", "address", "size"])
        for name, address, size, _ in out:
            writer.writerow([name, f"0x{address:08X}", f"0x{size:X}"])
    print(f"escrito: {args.salida}")
    return 0


if __name__ == "__main__":
    sys.exit(main())

#!/usr/bin/env python3
"""Quita de una unidad AOT el registro y los wrappers de imports duplicados.

`psp_recomp` en modo manual escribe al final de CADA unidad su propia
`void register_generated_functions(Runtime&)` y una copia de los 229 wrappers
`static void import_N(...)`. Al compilar varias unidades con el
`generated_registry.cpp` propio, todas definen el mismo simbolo global y el
enlazador falla:

    duplicate symbol: psprecomp::register_generated_functions(psprecomp::Runtime&)

Este filtro elimina ese bloque (y los wrappers, que quedan sin uso) y deja la
unidad solo con las funciones `sub_XXXXXXXX`. El registro unico lo genera
`tools/registro_aot.py`.

Uso:
  tools/limpiar_unidad_aot.py profiles/pes6/generated/part_0000.cpp
  tools/limpiar_unidad_aot.py profiles/pes6/generated/*.cpp
  tools/limpiar_unidad_aot.py --check profiles/pes6/generated/*.cpp
  tools/limpiar_unidad_aot.py -o salida.cpp entrada.cpp
"""
import argparse
import glob
import sys

TARGETS = ("static void import_", "void register_generated_functions(")


def find_block_end(text, start):
    """Devuelve el indice del `}` que cierra el primer `{` tras start."""
    brace = text.find("{", start)
    if brace < 0:
        raise ValueError("bloque sin llave de apertura")
    depth = 0
    i = brace
    n = len(text)
    while i < n:
        c = text[i]
        if c == "/" and i + 1 < n:
            if text[i + 1] == "/":
                j = text.find("\n", i + 2)
                i = n if j < 0 else j + 1
                continue
            if text[i + 1] == "*":
                j = text.find("*/", i + 2)
                if j < 0:
                    raise ValueError("comentario sin cerrar")
                i = j + 2
                continue
        if c == "\\":
            i += 2
            continue
        if c == '"' or c == "'":
            quote = c
            i += 1
            while i < n:
                if text[i] == "\\":
                    i += 2
                    continue
                if text[i] == quote:
                    i += 1
                    break
                i += 1
            continue
        if c == "{":
            depth += 1
        elif c == "}":
            depth -= 1
            if depth == 0:
                return i
        i += 1
    raise ValueError("bloque sin cerrar")


def strip_units(path):
    with open(path) as fh:
        text = fh.read()
    removed = {"registry": 0, "imports": 0}
    changed = True
    while changed:
        changed = False
        for target in TARGETS:
            pos = 0
            while True:
                at = text.find(target, pos)
                if at < 0:
                    break
                # Solo definiciones a principio de linea (no llamadas).
                line_start = text.rfind("\n", 0, at) + 1
                if text[line_start:at].strip():
                    pos = at + 1
                    continue
                end = find_block_end(text, at)
                while end + 1 < len(text) and text[end + 1] in "\r\n":
                    end += 1
                text = text[:line_start] + text[end + 1:]
                removed["registry" if target.startswith("void register") else "imports"] += 1
                changed = True
                pos = line_start
    return text, removed


def main():
    ap = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    ap.add_argument("archivos", nargs="+", help="unidades .cpp (admite globs)")
    ap.add_argument("-o", "--salida", help="escribir solo la primera entrada aqui")
    ap.add_argument("--check", action="store_true",
                    help="no escribe; solo informa de lo que quitaria")
    args = ap.parse_args()

    paths = []
    for pattern in args.archivos:
        matches = sorted(glob.glob(pattern))
        paths.extend(matches or [pattern])
    if len(paths) > 1 and args.salida:
        raise SystemExit("--salida solo vale con una unidad")

    total = {"registry": 0, "imports": 0}
    for path in paths:
        try:
            text, removed = strip_units(path)
        except (OSError, ValueError) as exc:
            print(f"{path}: {exc}", file=sys.stderr)
            return 1
        total["registry"] += removed["registry"]
        total["imports"] += removed["imports"]
        action = "quitaria" if args.check else "limpiada"
        print(f"{path}: registry={removed['registry']} imports={removed['imports']} ({action})")
        if not args.check:
            out = args.salida or path
            with open(out, "w") as fh:
                fh.write(text)

    print(f"total: registry={total['registry']} imports={total['imports']}")
    if total["registry"] == 0:
        print("aviso: no se encontro ningun registro; ¿ya estaba limpia?", file=sys.stderr)
    return 0


if __name__ == "__main__":
    sys.exit(main())

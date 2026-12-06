#!/usr/bin/env python3
"""Genera el registro C++ del corpus AOT (funciones + wrappers de imports).

Entrada: CSV de funciones de psp_analyze/codegen y CSV de imports.
Salida: generated_registry.cpp con `register_generated_functions(Runtime&)`.

Ademas de las entradas de funcion, registra los destinos de tabla de salto
(`--tablas`, CSV de `tools/tablas_salto.py --tablas-csv`) en el wrapper de la
funcion que los contiene. El generador ya emite esos bloques como etiquetas
internas (`L_XXXXXXXX`) y la tabla de despacho de la unidad sabe entrar en
ellas, pero el registro unico solo daba de alta los inicios de funcion: al
volver de un `jr` por tabla el dispatcher no encontraba nada en ese PC. Esto
sustituye a los parches nativos (p.ej. 0x08984DEC en sub_08984DC0).

Uso:
  registro_aot.py DIR_GENERADO functions.csv imports.csv
  registro_aot.py DIR_GENERADO functions.csv imports.csv --tablas tablas.csv
"""
import argparse
import csv
import os
import re
import sys

HEADER = """#include "psprecomp/runtime.hpp"

namespace psprecomp {
@DECLS@

@IMPORTS@

void register_generated_functions(Runtime &runtime) {
@REGS@
}
}  // namespace psprecomp
"""

ENTRY_DEF = re.compile(r"void (sub_[0-9A-Fa-f]{8})_entry\(")
GOTO_LABEL = re.compile(r"goto L_([0-9A-Fa-f]{8});")
CASE_LABEL = re.compile(r"case (?:0x[0-9A-Fa-f]+|\d+)u?: goto L_([0-9A-Fa-f]{8});")


def read_csv(path):
    with open(path, newline="") as fh:
        return list(csv.DictReader(fh))


def part_labels(generated_dir):
    """Mapa etiqueta -> (inicio de funcion, wrappers que la contienen)."""
    labels = {}
    for name in sorted(os.listdir(generated_dir)):
        if not name.startswith("part_") or not name.endswith(".cpp"):
            continue
        with open(os.path.join(generated_dir, name), "r", errors="replace") as fh:
            text = fh.read()
        matches = list(ENTRY_DEF.finditer(text))
        for index, match in enumerate(matches):
            start = int(match.group(1)[4:], 16)
            end = matches[index + 1].start() if index + 1 < len(matches) else len(text)
            body = text[match.end():end]
            for label in GOTO_LABEL.findall(body):
                address = int(label, 16)
                owners = labels.setdefault(address, [])
                if start not in owners:
                    owners.append(start)
    return labels


def pick_owner(owners, address):
    """Wrapper mas especifico: la funcion mas cercana por debajo del destino."""
    below = [start for start in owners if start <= address]
    return max(below) if below else min(owners)


def main():
    ap = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    ap.add_argument("generated_dir")
    ap.add_argument("funciones")
    ap.add_argument("imports")
    ap.add_argument("--tablas",
                    help="CSV de destinos de tabla (tablas_salto.py --tablas-csv)")
    ap.add_argument("--check", action="store_true",
                    help="no escribe; cuenta destinos resueltos")
    args = ap.parse_args()
    out_dir, funcs_csv, imports_csv = args.generated_dir, args.funciones, args.imports
    funcs = read_csv(funcs_csv)
    imports = read_csv(imports_csv)

    decls, regs, imp_wraps, imp_regs = [], [], [], []
    for i, row in enumerate(imports):
        addr = int(row["stub_address"], 0)
        nid = int(row["nid"], 0)
        lib = row["library"]
        name = row.get("name") or f"nid_{nid:08X}"
        imp_wraps.append("""static void pes6_import_@SLOT@(Runtime &rt, AllegrexContext &ctx) {
    const std::uint32_t import_pc = ctx.pc;
    const std::uint32_t return_address = ctx.gpr[31];
    rt.invoke_import_cached(@SLOT@u, "@LIB@", @NID@u, ctx);
    if (ctx.pc == import_pc) ctx.pc = return_address;
}
""".replace("@SLOT@", str(i))
                         .replace("@LIB@", lib)
                         .replace("@NID@", f"0x{nid:08X}"))
        imp_regs.append(
            f'    runtime.register_function(0x{addr:08X}u, pes6_import_{i}, "{lib}!{name}");')

    seen = set()
    starts = set()
    for row in funcs:
        addr = int(row["address"], 0)
        if addr in seen:
            continue
        seen.add(addr)
        starts.add(addr)
        sym = f"sub_{addr:08X}"
        decls.append(f"void {sym}(Runtime &, AllegrexContext &);")
        regs.append(f'    runtime.register_function(0x{addr:08X}u, {sym}, "{sym}");')

    extra = 0
    missing = 0
    if args.tablas:
        labels = part_labels(out_dir)
        targets = []
        tseen = set()
        for row in read_csv(args.tablas):
            address = int(row["target"], 0)
            if address in tseen:
                continue
            tseen.add(address)
            if address in starts:
                continue
            owners = labels.get(address)
            if not owners:
                missing += 1
                continue
            targets.append((address, pick_owner(owners, address)))
        for address, owner in sorted(targets):
            sym = f"sub_{owner:08X}"
            regs.append(f'    runtime.register_function(0x{address:08X}u, {sym}, '
                        f'"{sym}+0x{address - owner:X}");')
        extra = len(targets)
        print(f"tablas: {len(tseen)} destinos unicos, {extra} registrados, "
              f"{missing} sin etiqueta generada")

    text = (HEADER.replace("@DECLS@", "\n".join(decls))
            .replace("@IMPORTS@", "\n".join(imp_wraps))
            .replace("@REGS@", "\n".join(regs + imp_regs)))
    if args.check:
        print(f"funciones {len(seen)}, imports {len(imports)}, "
              f"destinos de tabla {extra}")
        return 0
    os.makedirs(out_dir, exist_ok=True)
    path = os.path.join(out_dir, "generated_registry.cpp")
    with open(path, "w") as fh:
        fh.write(text)
    print(f"{path}: {len(seen)} funciones, {imports and len(imports) or 0} imports, "
          f"{extra} destinos de tabla")
    return 0


if __name__ == "__main__":
    sys.exit(main())

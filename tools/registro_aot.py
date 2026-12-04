#!/usr/bin/env python3
"""Genera el registro C++ del corpus AOT (funciones + wrappers de imports).

Entrada: CSV de funciones de psp_analyze/codegen y CSV de imports.
Salida: generated_registry.cpp con `register_generated_functions(Runtime&)`.

Uso: registro_aot.py generated_dir functions.csv imports.csv
"""
import csv
import os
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

IMPORT_WRAP = """static void pes6_import_@SLOT@(Runtime &rt, AllegrexContext &ctx) {
    const std::uint32_t import_pc = ctx.pc;
    const std::uint32_t return_address = ctx.gpr[31];
    rt.invoke_import_cached(@SLOT@u, "@LIB@", @NID@u, ctx);
    if (ctx.pc == import_pc) ctx.pc = return_address;
}
"""


def read_csv(path):
    with open(path, newline="") as fh:
        return list(csv.DictReader(fh))


def main():
    if len(sys.argv) != 4:
        print(__doc__.strip().splitlines()[-1])
        return 2
    out_dir, funcs_csv, imports_csv = sys.argv[1:4]
    funcs = read_csv(funcs_csv)
    imports = read_csv(imports_csv)

    decls, regs, imp_wraps, imp_regs = [], [], [], []
    for i, row in enumerate(imports):
        addr = int(row["stub_address"], 0)
        nid = int(row["nid"], 0)
        lib = row["library"]
        name = row.get("name") or f"nid_{nid:08X}"
        imp_wraps.append(IMPORT_WRAP.replace("@SLOT@", str(i))
                         .replace("@LIB@", lib)
                         .replace("@NID@", f"0x{nid:08X}"))
        imp_regs.append(
            f'    runtime.register_function(0x{addr:08X}u, pes6_import_{i}, "{lib}!{name}");')

    seen = set()
    for row in funcs:
        addr = int(row["address"], 0)
        if addr in seen:
            continue
        seen.add(addr)
        sym = f"sub_{addr:08X}"
        decls.append(f"void {sym}(Runtime &, AllegrexContext &);")
        regs.append(f'    runtime.register_function(0x{addr:08X}u, {sym}, "{sym}");')

    text = (HEADER.replace("@DECLS@", "\n".join(decls))
            .replace("@IMPORTS@", "\n".join(imp_wraps))
            .replace("@REGS@", "\n".join(regs + imp_regs)))
    os.makedirs(out_dir, exist_ok=True)
    path = os.path.join(out_dir, "generated_registry.cpp")
    with open(path, "w") as fh:
        fh.write(text)
    print(f"{path}: {len(seen)} funciones, {len(imports)} imports")
    return 0


if __name__ == "__main__":
    sys.exit(main())

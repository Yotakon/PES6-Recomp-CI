#!/usr/bin/env python3
"""Genera stubs HLE para los imports del perfil (devuelven 0 en v0).

Cada import se registra con su biblioteca y NID; los primeros N llamadas se
anuncian por stderr para localizar el orden real de arranque.

Uso: hle_stubs.py imports.csv salida.cpp
"""
import csv
import sys

HEADER = '''// Generado por tools/hle_stubs.py. Stubs HLE provisionales de PES 6.
#include <cstdio>
#include <cstdlib>

#include "psprecomp/runtime.hpp"

namespace psprecomp {
namespace {
int g_hle_log_budget = -1;
void log_hle(const char *lib, std::uint32_t nid) {
    if (g_hle_log_budget < 0) {
        const char *env = std::getenv("PES6_HLE_LOG");
        g_hle_log_budget = env ? std::atoi(env) : 0;
    }
    if (g_hle_log_budget > 0) {
        --g_hle_log_budget;
        std::fprintf(stderr, "[hle] %s::0x%08X\\n", lib, nid);
    }
}
}  // namespace

void register_pes6_hle(Runtime &rt) {
@BODY@
}
}  // namespace psprecomp
'''

STUB = '''    rt.register_hle("{lib}", 0x{nid:08X}u, [](Runtime &, AllegrexContext &ctx) {{
        log_hle("{lib}", 0x{nid:08X}u);
        ctx.gpr[2] = 0u;
    }});'''


def main():
    if len(sys.argv) != 3:
        print(__doc__.strip().splitlines()[-1])
        return 2
    src, dst = sys.argv[1], sys.argv[2]
    with open(src, newline="") as fh:
        rows = list(csv.DictReader(fh))
    body = []
    seen = set()
    for row in rows:
        key = (row["library"], row["nid"])
        if key in seen:
            continue
        seen.add(key)
        body.append(STUB.format(lib=row["library"], nid=int(row["nid"], 0)))
    with open(dst, "w") as fh:
        fh.write(HEADER.replace("@BODY@", "\n".join(body)))
    print(f"{dst}: {len(body)} stubs HLE")
    return 0


if __name__ == "__main__":
    sys.exit(main())

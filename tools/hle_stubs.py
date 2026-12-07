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
#include <set>

#include "psprecomp/runtime.hpp"

namespace psprecomp {
namespace {
// Registra una sola vez cada stub provisional que el juego llega a llamar
// (maximo 400 lineas), para ver en el log de Android que HLE falta. Con
// PES6_HLE_LOG=N se registran ademas las N primeras llamadas repetidas.
int g_hle_log_budget = -1;
std::set<std::uint64_t> g_hle_seen;
void log_hle(const char *lib, std::uint32_t nid, const char *name) {
    if (g_hle_log_budget < 0) {
        const char *env = std::getenv("PES6_HLE_LOG");
        g_hle_log_budget = env ? std::atoi(env) : 0;
    }
    const std::uint64_t key = (static_cast<std::uint64_t>(lib[3]) << 40) ^
                              (static_cast<std::uint64_t>(lib[4]) << 32) ^ nid;
    if (g_hle_seen.size() < 400 && g_hle_seen.insert(key).second) {
        std::fprintf(stderr, "[hle-stub] %s::%s 0x%08X (primera llamada)\\n", lib, name, nid);
    }
    if (g_hle_log_budget > 0) {
        --g_hle_log_budget;
        std::fprintf(stderr, "[hle] %s::%s 0x%08X\\n", lib, name, nid);
    }
}
}  // namespace

void register_pes6_hle(Runtime &rt) {
@BODY@
}
}  // namespace psprecomp
'''

STUB = '''    rt.register_hle("{lib}", 0x{nid:08X}u, [](Runtime &, AllegrexContext &ctx) {{
        log_hle("{lib}", 0x{nid:08X}u, "{name}");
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
        body.append(STUB.format(lib=row["library"], nid=int(row["nid"], 0),
                                name=row.get("name") or "?"))
    with open(dst, "w") as fh:
        fh.write(HEADER.replace("@BODY@", "\n".join(body)))
    print(f"{dst}: {len(body)} stubs HLE")
    return 0


if __name__ == "__main__":
    sys.exit(main())

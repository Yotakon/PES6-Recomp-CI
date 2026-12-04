#!/usr/bin/env bash
# Genera el corpus AOT por lotes pequenos (bajo pico de CPU/RAM) y su registro.
#
# Uso: ./generar_aot.sh [ELF] [FUNCIONES_CSV] [LOTE]
#   ELF            por defecto assets/pes6_EBOOT.ELF
#   FUNCIONES_CSV  por defecto profiles/pes6/analysis/pes6_functions.csv
#   LOTE           funciones por unidad (300 por defecto)
#
# Salida: profiles/pes6/generated/part_NNNN.cpp + generated_registry.cpp
# Requiere psp_recomp ya compilado (build/psprecomp/psp_recomp).
set -euo pipefail
cd "$(dirname "$0")/../../.." || exit 1

ELF=${1:-assets/pes6_EBOOT.ELF}
CSV=${2:-profiles/pes6/analysis/pes6_functions.csv}
LOTE=${3:-300}
INT=$(command -v taskset >/dev/null && echo "taskset -c 0-3" || echo "")

BIN=build/psprecomp/psp_recomp
[ -x "$BIN" ] || { echo "falta $BIN: compila el framework primero" >&2; exit 1; }
[ -f "$CSV" ] || { echo "falta $CSV" >&2; exit 1; }

OUT=profiles/pes6/generated
TMP=${TMPDIR:-$PREFIX/tmp}/pes6recomp-lotes
mkdir -p "$OUT" "$TMP"
rm -f "$OUT"/part_*.cpp "$OUT/generated_units.hpp" "$OUT/generated_registry.cpp"
rm -f "$TMP"/f_* "$TMP/chunk.csv"
head -1 "$CSV" > "$TMP/head.csv"
tail -n +2 "$CSV" | split -l "$LOTE" -d -a 4 - "$TMP/f_"

n=0
for f in "$TMP"/f_*; do
    cat "$TMP/head.csv" "$f" > "$TMP/chunk.csv"
    $INT nice -n 19 "$BIN" "$ELF" "$TMP/chunk.csv" "$OUT/part_$(printf '%04d' "$n").cpp" >/dev/null
    n=$((n + 1))
    sleep 0.2
done
python3 tools/registro_aot.py "$OUT" "$CSV" profiles/pes6/analysis/pes6_imports.csv
echo "lotes: $n, tamano: $(du -sh "$OUT" | cut -f1)"

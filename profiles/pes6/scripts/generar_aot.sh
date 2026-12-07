#!/usr/bin/env bash
# Genera el corpus AOT por lotes pequenos (bajo pico de CPU/RAM), su registro y
# los trampolines de reanudacion intra-funcion.
#
# Uso: ./generar_aot.sh [ELF] [FUNCIONES_CSV] [LOTE]
#   ELF            por defecto assets/pes6_EBOOT.ELF
#   FUNCIONES_CSV  por defecto el merge AOT+verificados si existe
#                  (profiles/pes6/analysis/pes6_functions_merge.csv); si no,
#                  profiles/pes6/analysis/pes6_functions_aot.csv
#   LOTE           funciones por unidad (300 por defecto)
#
# El CSV de psp_analyze trae `instructions`, no `size`. Se convierte antes de
# llamar a psp_recomp (que lee el tercer campo como tamano en bytes); ademas
# psp_analyze no cuenta los delay slots, asi que con `--elf` se recalcula el
# final real de cada funcion (tools/extremos_funciones.py). Sin esa correccion
# el retorno de un `jal` al final de una funcion caia fuera del AOT y el
# dispatcher paraba con "No recompiled function registered at 0x...".
#
# psp_recomp repite en cada unidad el registro global y los wrappers de imports:
# se quitan para que enlace el registro unico. Los retornos internos necesitan
# tools/resume_stubs.py, que se regenera al final.
#
# Salida: profiles/pes6/generated/part_NNNN.cpp + generated_registry.cpp,
#         profiles/pes6/host/resume_stubs.cpp
# Requiere psp_recomp ya compilado (build/psprecomp/psp_recomp).
set -euo pipefail
cd "$(dirname "$0")/../../.." || exit 1

ELF=${1:-assets/pes6_EBOOT.ELF}
DEFAULT_CSV=profiles/pes6/analysis/pes6_functions_aot.csv
if [ -f profiles/pes6/analysis/pes6_functions_merge.csv ]; then
    DEFAULT_CSV=profiles/pes6/analysis/pes6_functions_merge.csv
fi
CSV=${2:-$DEFAULT_CSV}
LOTE=${3:-300}
SEEDS=profiles/pes6/analysis/pes6_functions.csv
TABLAS=${TABLAS:-profiles/pes6/analysis/pes6_tablas_destinos.csv}
[ -f "$TABLAS" ] || TABLAS=""
INT=$(command -v taskset >/dev/null && echo "taskset -c 0-3" || echo "")

BIN=build/psprecomp/psp_recomp
[ -x "$BIN" ] || { echo "falta $BIN: compila antes el framework" >&2; exit 1; }
[ -f "$CSV" ] || { echo "falta $CSV" >&2; exit 1; }
[ -f "$ELF" ] || { echo "falta $ELF" >&2; exit 1; }

OUT=profiles/pes6/generated
TMP=$(mktemp -d "${TMPDIR:-${PREFIX:-/tmp}/tmp}/pes6recomp-lotes.XXXXXX")
trap 'rm -rf "$TMP"' EXIT
mkdir -p "$OUT" "$TMP"
rm -f "$OUT"/part_*.cpp "$OUT/generated_units.hpp" "$OUT/generated_registry.cpp"

# psp_recomp espera name,address,size(hex). psp_analyze da instructions.
python3 tools/preparar_csv_aot.py "$CSV" "$TMP/funciones_size.csv" \
    --elf "$ELF" --seeds "$SEEDS" ${TABLAS:+--extra "$TABLAS"}
head -1 "$TMP/funciones_size.csv" > "$TMP/head.csv"
tail -n +2 "$TMP/funciones_size.csv" | split -l "$LOTE" -d -a 4 - "$TMP/f_"

n=0
for f in "$TMP"/f_*; do
    cat "$TMP/head.csv" "$f" > "$TMP/chunk.csv"
    PART="$OUT/part_$(printf '%04d' "$n").cpp"
    $INT nice -n 19 "$BIN" "$ELF" "$TMP/chunk.csv" "$PART" >/dev/null
    python3 tools/limpiar_unidad_aot.py "$PART" >/dev/null
    n=$((n + 1))
    sleep 0.2
done
python3 tools/registro_aot.py "$OUT" "$TMP/funciones_size.csv" profiles/pes6/analysis/pes6_imports.csv \
    ${TABLAS:+--tablas "$TABLAS"}
python3 tools/resume_stubs.py "$ELF" "$CSV" profiles/pes6/host/resume_stubs.cpp --seeds "$SEEDS"
echo "tablas: ${TABLAS:-sin CSV de destinos}"
echo "lotes: $n, tamano: $(du -sh "$OUT" | cut -f1)"

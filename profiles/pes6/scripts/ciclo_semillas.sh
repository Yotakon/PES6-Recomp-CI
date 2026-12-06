#!/usr/bin/env bash
# Ciclo automatico de semillas para el corpus --auto, con red de seguridad.
#
# Uso: ciclo_semillas.sh [ITERACIONES] [DESPACHOS]
#
# - Ejecuta el binario con PES6_MISSES y recoge los pc sin traducir.
# - Valida cada direccion (alineada, dentro de .text, decodifica).
# - Anade las validas al CSV y regenera con timeout. Si la regeneracion expira,
#   revierte esas semillas y las apunta en pes6_semillas_descartadas.txt.
set -euo pipefail
cd "$(dirname "$0")/../../.." || exit 1

ITERS=${1:-6}
DISP=${2:-300000000}
BIN=build/auto/pes6/pes6_native
ELF=assets/pes6_EBOOT.ELF
SEEDS=profiles/pes6/analysis/pes6_semillas_auto.csv
DESCARTADAS=profiles/pes6/analysis/pes6_semillas_descartadas.txt
MISSES=build/auto/misses_ciclo.csv
REGEN_TIMEOUT=${REGEN_TIMEOUT:-300}
OUT=profiles/pes6/generated
TMP=${TMPDIR:-$PREFIX/tmp}

touch "$DESCARTADAS"
[ -x "$BIN" ] || { echo "falta $BIN (compila build/auto)" >&2; exit 1; }

regen() {
    timeout "$REGEN_TIMEOUT" nice -n 19 ./build/psprecomp/psp_recomp \
        "$ELF" --auto "$OUT" 0x08804000 8192 "$SEEDS" > /dev/null 2>&1
}

for i in $(seq 1 "$ITERS"); do
    rm -f "$MISSES"
    timeout 240 env PES6_MISSES="$MISSES" "$BIN" "$ELF" --run "$DISP" \
        > build/auto/ciclo.log 2>&1 || true
    tail -2 build/auto/ciclo.log | sed "s/^/[iter $i] /"

    NUEVOS=$(python3 tools/validar_semillas.py "$ELF" "$SEEDS" "$MISSES" "$DESCARTADAS")
    echo "[iter $i] semillas nuevas validas: $NUEVOS"
    if [ "$NUEVOS" = "0" ]; then
        echo "[iter $i] sin semillas nuevas; fin"
        break
    fi

    cp "$SEEDS" "$TMP/seeds_antes.txt"
    if regen; then
        echo "[iter $i] corpus regenerado en <${REGEN_TIMEOUT}s"
    else
        echo "[iter $i] regeneracion lenta o fallida: revierto las nuevas"
        cp "$TMP/seeds_antes.txt" "$SEEDS"
        python3 - "$MISSES" "$DESCARTADAS" <<'PY2'
import csv, sys
vistos = {l.strip() for l in open(sys.argv[2]) if l.strip()}
with open(sys.argv[2], "a") as fh:
    for r in csv.DictReader(open(sys.argv[1])):
        pc = r["pc"]
        if pc != "0x00000000" and pc not in vistos:
            fh.write(pc + "\n")
            vistos.add(pc)
PY2
        regen || true
    fi
    nice -n 19 taskset -c 0-3 ninja -C build/auto -j2 pes6_native > /dev/null 2>&1
done

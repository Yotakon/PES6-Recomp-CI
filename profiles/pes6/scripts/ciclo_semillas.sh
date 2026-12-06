#!/usr/bin/env bash
# Ciclo automatico de semillas del corpus --auto.
#
# Uso: ciclo_semillas.sh [ITERACIONES] [DESPACHOS]
#
# Cada iteracion:
#   1. ejecuta el port con PES6_MISSES (recoge PC sin traducir),
#   2. valida y anade las semillas nuevas que caen en .text del ELF,
#   3. regenera el corpus con timeout y recompila en incremental,
#   4. para si no hay semillas nuevas, si aparece un frame o si se agota el tope.
#
# El generador NO usa taskset: en los nucleos pequenos tarda ~6x mas (ver
# docs/RENDIMIENTO.md). La compilacion si va a 0-3 para no calentar.
set -uo pipefail
cd "$(dirname "$0")/../../.." || exit 1

ITERS=${1:-8}
DISP=${2:-400000000}
BIN=build/auto/pes6/pes6_native
ELF=assets/pes6_EBOOT.ELF
SEEDS=profiles/pes6/analysis/pes6_semillas_auto.csv
DESCARTADAS=profiles/pes6/analysis/pes6_semillas_descartadas.txt
MISSES=build/auto/misses_ciclo.csv
LOG=build/auto/ciclo_semillas.log
REGEN_TIMEOUT=${REGEN_TIMEOUT:-300}
OUT=profiles/pes6/generated
TMP=${TMPDIR:-${PREFIX:-/tmp}/tmp}

touch "$DESCARTADAS"
[ -x "$BIN" ] || { echo "falta $BIN (compila build/auto)" >&2; exit 1; }

inicio=$(date +%s)
for i in $(seq 1 "$ITERS"); do
    rm -f "$MISSES"
    T0=$(date +%s)
    timeout 300 env PES6_MISSES="$MISSES" "$BIN" "$ELF" --run "$DISP" \
        > build/auto/ciclo.log 2>&1
    rc=$?
    parada=$(grep -m1 "parada:" build/auto/ciclo.log | sed 's/^\[hilo [0-9]*\] //')
    NUEVOS=$(python3 tools/validar_semillas.py "$ELF" "$SEEDS" "$MISSES" "$DESCARTADAS")
    total=$(grep -c . "$SEEDS")
    echo "[iter $i] rc=$rc $(( $(date +%s) - T0 ))s semillas_nuevas=$NUEVOS total=$total ${parada:+| $parada}" \
        | tee -a "$LOG"

    if grep -qE "sceDisplaySetFrameBuf|\[present\]" build/auto/ciclo.log; then
        echo "[iter $i] frame detectado; fin" | tee -a "$LOG"
        break
    fi
    if [ "$NUEVOS" = "0" ]; then
        echo "[iter $i] sin semillas nuevas; fin" | tee -a "$LOG"
        break
    fi

    if ! timeout "$REGEN_TIMEOUT" ./build/psprecomp/psp_recomp "$ELF" --auto "$OUT" \
            0x08804000 8192 "$SEEDS" > /dev/null 2>&1; then
        echo "[iter $i] regeneracion lenta o fallida; revierto las nuevas" | tee -a "$LOG"
        # Quita las ultimas $NUEVOS lineas y las apunta como descartadas.
        head -n "-$NUEVOS" "$SEEDS" > "$TMP/seeds_ok.txt"
        tail -n "$NUEVOS" "$SEEDS" >> "$DESCARTADAS"
        mv "$TMP/seeds_ok.txt" "$SEEDS"
        continue
    fi

    if ! nice -n 19 taskset -c 0-3 ninja -C build/auto -j2 pes6_native \
            > build/auto/ciclo_build.log 2>&1; then
        echo "[iter $i] build fallido; ver build/auto/ciclo_build.log" | tee -a "$LOG"
        break
    fi
    echo "[iter $i] corpus y binario al dia ($(grep -c generated_unit profiles/pes6/generated/generated_units.hpp) unidades)" \
        | tee -a "$LOG"
done
echo "[ciclo] fin: $(( $(date +%s) - inicio ))s, $(grep -c . "$SEEDS") semillas" | tee -a "$LOG"

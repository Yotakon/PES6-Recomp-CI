#!/usr/bin/env bash
# Banco de pruebas de rendimiento del GE (Termux/PC, sin ventana).
#
# Uso: bench_ge.sh [SEGUNDOS] [BINARIO] [--cpu]
#   SEGUNDOS  duracion (por defecto 20)
#   BINARIO   ruta a pes6_native (por defecto build/auto/pes6/pes6_native)
#   --cpu     fuerza la ruta CPU (PES6_GE_GPU=0) para comparar
#
# Ejecuta el port con presentacion Vulkan (swapchain headless) y PES6_PERF=1,
# y resume las lineas [perf]: fps medio/minimo y ms por etapa. El log completo
# queda en el temporal de la sesion.
set -u

SECS=20
BIN="build/auto/pes6/pes6_native"
CPU=0
for arg in "$@"; do
    case "$arg" in
        --cpu) CPU=1 ;;
        *) if [[ "$arg" =~ ^[0-9]+$ ]]; then SECS=$arg; else BIN=$arg; fi ;;
    esac
done

cd "$(dirname "$0")/.." || exit 1
[ -x "$BIN" ] || { echo "falta $BIN (compila pes6_native)" >&2; exit 1; }
OUT=${TMPDIR:-${PREFIX:-/data/data/com.termux/files/usr}/tmp}/opencode
mkdir -p "$OUT"
LOG="$OUT/bench_ge_$(date +%H%M%S).log"

env PES6_PRESENT=1 PES6_PERF=1 PES6_GE_SCALE=1 ${CPU:+PES6_GE_GPU=0} \
    timeout "$SECS" "$BIN" assets/pes6_EBOOT.ELF --run 2000000000 > "$LOG" 2>&1
echo "log: $LOG"

if ! grep -q "\[perf\]" "$LOG"; then
    echo "sin lineas [perf]: revisa que haya swapchain Vulkan y que el juego presente" >&2
    tail -5 "$LOG" >&2
    exit 1
fi

awk '
    /\[perf\]/ {
        fps = frame = raster = submit = present = cpuconv = 0
        for (i = 1; i <= NF; i++) {
            split($i, kv, "=")
            if (kv[1] == "fps") fps = kv[2]
            if (kv[1] == "frame") frame = kv[2] + 0
            if (kv[1] == "raster") raster = kv[2] + 0
            if (kv[1] == "submit") submit = kv[2] + 0
            if (kv[1] == "present") present = kv[2] + 0
            if (kv[1] == "cpuconv") cpuconv = kv[2] + 0
        }
        n++; sfps += fps; if (n == 1 || fps < mfps) mfps = fps
        sframe += frame; sraster += raster; ssubmit += submit
        spresent += present; scpu += cpuconv
    }
    END {
        if (n == 0) { print "sin muestras"; exit 1 }
        printf "muestras=%d  fps medio=%.1f  fps minimo=%.1f\n", n, sfps / n, mfps
        printf "ms/frame medio=%.2f  raster=%.2f  submit=%.2f  present=%.2f  cpuconv=%.2f\n",
               sframe / n, sraster / n, ssubmit / n, spresent / n, scpu / n
    }
' "$LOG"

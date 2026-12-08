#!/usr/bin/env bash
# Oraculo de partido con PPSSPPHeadless: navega con --press (mando scriptado),
# captura frames a tiempos emulados y, opcionalmente, el log HLE completo.
#
# Uso:
#   oraculo_partido.sh ISO DIR [PRESIONES] [SEGUNDOS] [TIEMPOS_CAPTURA]
#
#   ISO               ISO PAL de PES 6 (por defecto $HOME/pes6data/ULES00476.iso)
#   DIR               carpeta de salida (por defecto build/evidencia/oraculo_partido)
#   PRESIONES         secuencia --press: "SEG:MASCARA[:DURACION],..."
#                     (mascaras sceCtrl: START=8, CRUZ=16384, CIRCULO=8192,
#                      ARRIBA=16, ABAJO=64, IZQUIERDA=128, DERECHA=32,
#                      TRIANGULO=4096, CUADRADO=32768, L=256, R=512)
#   SEGUNDOS          segundos emulados a ejecutar (por defecto 90)
#   TIEMPOS_CAPTURA   segundos emulados de captura, separados por espacios
#                     (por defecto 35 45 55 65 75 85)
#
# Variables:
#   LOG=1        guarda el log HLE completo (ref.log; puede ocupar decenas de MB)
#   ESTADO=FILE  guarda un save state al terminar (--save-state)
#   MEMSTICK=DIR memstick escribible (necesario para crear el Option File)
#   FULL=1       ademas del state, intenta capturar el estado en el partido
#
# El binario permitido es $HOME/pptest/PPSSPPHeadless-native/PPSSPPHeadless.
# Se ejecuta con taskset 0-3 y nice -n 19, como el resto de pruebas.
set -euo pipefail

case "${1:-}" in
    -h|--help) sed -n '2,29p' "$0"; exit 0 ;;
esac

PP=${PP:-$HOME/pptest/PPSSPPHeadless-native/PPSSPPHeadless}
ISO=${1:-$HOME/pes6data/ULES00476.iso}
OUT=${2:-build/evidencia/oraculo_partido}
PRESS=${3:-"35:8,40:16384,45:8,50:16384,55:8,60:16384,65:16384,70:16384,75:16384,80:16384,85:16384,90:8,95:16384,100:16384,105:16384,110:16384,115:16384,120:8,125:16384,130:16384,135:8"}
SEG=${4:-170}
TIEMPOS=${5:-"140 150 160"}

[ -x "$PP" ] || { echo "falta $PP" >&2; exit 1; }
[ -f "$ISO" ] || { echo "falta la ISO: $ISO" >&2; exit 1; }
mkdir -p "$OUT"

shots=""
for t in $TIEMPOS; do
    shots="${shots:+$shots,}$t:$OUT/p$t.png"
done
args=(--cpu=interpreter --graphics=software
      --press "$PRESS"
      --timeout-emulated="$SEG"
      --timeout-wall=$((SEG * 8 + 120))
      --screenshot-at="$shots")
if [ "${LOG:-0}" = "1" ]; then
    args+=(-v --log)
fi
if [ -n "${ESTADO:-}" ]; then
    args+=(--save-state "$ESTADO")
fi
if [ -n "${MEMSTICK:-}" ]; then
    args+=(--memstick "$MEMSTICK")
fi

{
    echo "comando: $PP ${args[*]} $ISO"
    echo "ppsspp: $("$PP" --version 2>&1 | head -1)"
    sha256sum "$ISO"
    sha256sum "$PP"
} > "$OUT/comando.txt"

set +e
timeout $((SEG * 8 + 150)) taskset -c 0-3 nice -n 19 "$PP" "${args[@]}" "$ISO" \
    > "$OUT/ref.log" 2>&1
rc=$?
set -e
echo "rc=$rc lineas=$(wc -l < "$OUT/ref.log") capturas=$(ls "$OUT"/p*.png 2>/dev/null | wc -l)"
if [ -f "$OUT/ref.log" ]; then
    grep -oE "sce[A-Za-z0-9_]+" "$OUT/ref.log" | sort | uniq -c | sort -rn \
        | head -40 > "$OUT/ref_resumen.txt" || true
    echo "resumen: $OUT/ref_resumen.txt"
fi

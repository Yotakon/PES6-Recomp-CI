#!/usr/bin/env bash
# Vuelca el contexto del GE de PES 6 corriendo la ISO en PPSSPPHeadless y lo
# deja en un log, para compararlo con el runtime propio (src/ge, host/ge_hle).
#
# Uso: oraculo_ge.sh ISO [PUERTO] [SEGUNDOS]
#   ISO        ruta de ULES00476.iso
#   PUERTO     puerto del depurador WebSocket (por defecto 1234)
#   SEGUNDOS   tiempo de vigilancia tras conectar (por defecto 90)
#
# Ejemplo:
#   tools/oraculo_ge.sh ~/pes6data/ULES00476.iso 1234 90
#
# Requiere el PPSSPPHeadless permitido y tools/wsdbg_ppsspp.py. El emulador se
# para al terminar. El log va al directorio temporal de la sesion.
set -u

ISO=${1:?falta la ruta de la ISO}
PORT=${2:-1234}
SECS=${3:-90}
PP="$HOME/pptest/PPSSPPHeadless-native/PPSSPPHeadless"
OUT=${TMPDIR:-${PREFIX:-/data/data/com.termux/files/usr}/tmp}/opencode
LOG="$OUT/oraculo_ge_$(date +%H%M%S).log"
mkdir -p "$OUT"

[ -x "$PP" ] || { echo "falta $PP" >&2; exit 1; }
[ -f "$ISO" ] || { echo "no existe la ISO: $ISO" >&2; exit 1; }
DIR=$(cd "$(dirname "$0")/.." && pwd)

echo "PPSSPP: $PP  ISO: $ISO  puerto $PORT  ${SECS}s" | tee "$LOG"
setsid taskset -c 0-3 nice -n 19 "$PP" --debugger-run "$PORT" "$ISO" \
    > "$OUT/ppsspp_ge.log" 2>&1 < /dev/null &
PP_PID=$!

cleanup() { kill "$PP_PID" 2>/dev/null; }
trap cleanup EXIT

# El servidor tarda en escuchar; se reintenta hasta 30 s.
for i in $(seq 1 30); do
    if python3 "$DIR/tools/wsdbg_ppsspp.py" "$PORT" info >> "$LOG" 2>&1; then
        break
    fi
    sleep 2
done

OUTDIR="$DIR/build/ge/oracle"
python3 "$DIR/tools/wsdbg_ppsspp.py" "$PORT" ge-ctx 2>&1 | tee -a "$LOG"
python3 "$DIR/tools/wsdbg_ppsspp.py" "$PORT" screenshot \
    --out "$OUTDIR/frame.png" --raw "$OUTDIR/frame.bin" 2>&1 | tee -a "$LOG"
python3 "$DIR/tools/wsdbg_ppsspp.py" "$PORT" ge-lists "$OUTDIR/lists" --follow \
    2>&1 | tee -a "$LOG"
echo "log: $LOG"

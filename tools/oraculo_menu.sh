#!/usr/bin/env bash
# Captura una secuencia de frames del menu de PES 6 desde PPSSPPHeadless.
#
# Uso: oraculo_menu.sh [ISO] [DIR_SALIDA] [PUERTO] [TIEMPOS]
#   ISO          ISO PAL de PES 6 (por defecto $HOME/pes6data/ULES00476.iso)
#   DIR_SALIDA   destino de PNG/BIN (por defecto build/evidencia/primer_frame/
#                oraculo)
#   PUERTO       puerto del depurador WebSocket (por defecto 1235)
#   TIEMPOS      segundos emulados en los que capturar, separados por espacios
#                (por defecto "0 3 6 9 12 15 18")
#
# Ejemplo:
#   tools/oraculo_menu.sh "$HOME/pes6data/ULES00476.iso" \
#     build/evidencia/primer_frame/oraculo 1235 "0 3 6 9 12 15 18"
#
# Lanza el unico PPSSPPHeadless permitido con taskset 0-3 y nice -n 19 en
# segundo plano, espera a que el depurador escuche y captura el framebuffer del
# GE a los tiempos EMULADOS indicados (no de reloj). Deja:
#   oraculo_TTT.png / .bin   capturas del framebuffer
#   capturas.tsv             resumen (color dominante, bbox, hash)
#   contacto.png             hoja de contactos para elegir el menu
#   info.tsv                 tiempo de reloj y us emulados de cada captura
#   comando.txt              comando exacto, version de PPSSPP y de la ISO
#   SHA256SUMS               hashes de toda la evidencia
# El emulador se para al terminar. No elige el frame: hay que revisar
# contacto.png y anotar la eleccion en eleccion.txt.
set -u

case "${1:-}" in
    -h|--help) sed -n '2,31p' "$0"; exit 0 ;;
esac

ISO=${1:-$HOME/pes6data/ULES00476.iso}
OUT=${2:-build/evidencia/primer_frame/oraculo}
PORT=${3:-1235}
TIEMPOS=${4:-"0 3 6 9 12 15 18"}
MAX_ESPERA=${MAX_ESPERA:-90}

PP="$HOME/pptest/PPSSPPHeadless-native/PPSSPPHeadless"
DIR=$(cd "$(dirname "$0")/.." && pwd)
WS="$DIR/tools/wsdbg_ppsspp.py"

[ -x "$PP" ] || { echo "falta $PP" >&2; exit 1; }
[ -f "$ISO" ] || { echo "no existe la ISO: $ISO" >&2; exit 1; }
[ -f "$WS" ] || { echo "falta $WS" >&2; exit 1; }
mkdir -p "$OUT"

{
    echo "# comando: tools/oraculo_menu.sh \"$ISO\" \"$OUT\" $PORT \"$TIEMPOS\""
    echo "# fecha: $(date -u +%Y-%m-%dT%H:%M:%SZ)"
    echo "# ppsspp: $PP"
    echo "# ppsspp_sha256: $(sha256sum "$PP" | cut -d' ' -f1)"
    echo "# iso: $ISO"
    echo "# iso_bytes: $(stat -c %s "$ISO")"
    echo "# iso_mtime: $(date -u -d "@$(stat -c %Y "$ISO")" +%Y-%m-%dT%H:%M:%SZ)"
    echo "# tiempos_emulados_s: $TIEMPOS"
} > "$OUT/comando.txt"

PP_LOG="$OUT/ppsspp.log"
INFO_TSV="$OUT/info.tsv"
: > "$INFO_TSV"
printf "objetivo_s\tus_antes\treal_s\tfichero\tsalida\n" >> "$INFO_TSV"

echo "PPSSPP: $PP"
echo "ISO:    $ISO"
echo "salida: $OUT  puerto $PORT  tiempos: $TIEMPOS"
setsid taskset -c 0-3 nice -n 19 "$PP" --debugger-run "$PORT" "$ISO" \
    > "$PP_LOG" 2>&1 < /dev/null &
PP_PID=$!
T0=$(date +%s)
cleanup() { kill "$PP_PID" 2>/dev/null; wait "$PP_PID" 2>/dev/null; }
trap cleanup EXIT

# Espera a que el depurador acepte conexiones (hasta 40 s).
READY=0
for _ in $(seq 1 40); do
    if python3 "$WS" "$PORT" info > /dev/null 2>&1; then
        READY=1
        break
    fi
    sleep 1
done
if [ "$READY" -ne 1 ]; then
    echo "el depurador no escucha en el puerto $PORT" >&2
    exit 1
fi

us_actual() {
    python3 "$WS" "$PORT" info 2>/dev/null \
        | sed -n 's/.* us \([0-9][0-9]*\).*/\1/p' | tail -1
}

FALLIDO=0
for T in $TIEMPOS; do
    case "$T" in
        ''|*[!0-9]*) echo "tiempo invalido: $T" >&2; exit 1 ;;
    esac
    OBJ=$((T * 1000000))
    DEADLINE=$(( $(date +%s) + MAX_ESPERA ))
    US=0
    TIMEOUT=no
    while :; do
        US=$(us_actual)
        [ -n "$US" ] || US=0
        if [ "$US" -ge "$OBJ" ]; then
            break
        fi
        if [ "$(date +%s)" -ge "$DEADLINE" ]; then
            TIMEOUT=si
            echo "aviso: no se alcanzaron ${T}s emulados (us=$US), capturo igual" >&2
            break
        fi
        sleep 0.5
    done

    BASE=$(printf "%s/oraculo_%03d" "$OUT" "$T")
    SALIDA=$(python3 "$WS" "$PORT" screenshot \
        --out "$BASE.png" --raw "$BASE.bin" 2>&1)
    RC=$?
    echo "t=${T}s us=$US timeout=$TIMEOUT $SALIDA"
    REAL=$(( $(date +%s) - T0 ))
    printf "%s\t%s\t%s\t%s\t%s\n" \
        "$T" "$US" "$REAL" "$(basename "$BASE").png" \
        "$(echo "$SALIDA" | tr '\t\n' '  ')" >> "$INFO_TSV"
    if [ "$RC" -ne 0 ]; then
        FALLIDO=1
        echo "fallo la captura de ${T}s: $SALIDA" >&2
        break
    fi
    if [ "$TIMEOUT" = "si" ]; then
        break
    fi
done

# Resumen y hashes aunque alguna captura haya fallado.
python3 "$DIR/tools/resumen_capturas.py" "$OUT" || FALLIDO=1
( cd "$OUT" && sha256sum oraculo_*.png oraculo_*.bin 2>/dev/null \
    > SHA256SUMS ) || true
echo "comando -> $OUT/comando.txt"
echo "hashes  -> $OUT/SHA256SUMS"
exit "$FALLIDO"

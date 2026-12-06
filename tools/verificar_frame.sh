#!/usr/bin/env bash
# Gate del hito 1: compara el PPM 512x272 del port con el oraculo 480x272.
#
# Uso: verificar_frame.sh PPM [ORACULO.png] [opciones]
#   PPM          frame del port (P6, 512x272, 417792 bytes de pixeles)
#   ORACULO.png  frame de menu del oraculo (por defecto
#                build/evidencia/primer_frame/oraculo/menu.png)
#
# Opciones:
#   --out-dir DIR   donde dejar diff.png/diff.log/diff.exit (dir del PPM)
#   --tol N         tolerancia por canal RGB (8)
#   --max-frac F    fraccion maxima de pixeles distintos (0.01 = 1 %)
#   --max-mean M    diferencia media maxima por canal (4.0)
#   --crop-x N      columna del PPM que pasa a x=0 (0)
#
# Criterio:
#   - El PPM debe ser P6 512x272 con 255 niveles (no se acepta otra geometria).
#   - El unico ajuste permitido es recortar las 512 columnas a las 480 visibles
#     del oraculo, desde x=0. No se reescala ni se recorta el oraculo.
#   - diff_frames.py debe devolver 0 con tol=8, max-frac=0.01 y max-mean=4.0.
#   - Un frame negro/uniforme devuelve 2 y se explica: no cuenta como frame.
#
# Codigo de salida: 0 pasa, 1 diferencias por encima del umbral, 2 PPM/oraculo
# invalido o frame sin contenido.
set -u

case "${1:-}" in
    -h|--help) sed -n '2,30p' "$0"; exit 0 ;;
esac
if [ $# -lt 1 ]; then
    echo "uso: verificar_frame.sh PPM [ORACULO.png] [opciones]" >&2
    echo "     verificar_frame.sh --help" >&2
    exit 2
fi

PPM=$1
shift
ORACULO=""
if [ $# -gt 0 ] && [ "${1#--}" = "$1" ]; then
    ORACULO=$1
    shift
fi
ORACULO=${ORACULO:-build/evidencia/primer_frame/oraculo/menu.png}

OUT_DIR=""
TOL=8
MAX_FRAC=0.01
MAX_MEAN=4.0
CROP_X=0
while [ $# -gt 0 ]; do
    case "$1" in
        --out-dir) OUT_DIR=${2:?}; shift 2 ;;
        --tol) TOL=${2:?}; shift 2 ;;
        --max-frac) MAX_FRAC=${2:?}; shift 2 ;;
        --max-mean) MAX_MEAN=${2:?}; shift 2 ;;
        --crop-x) CROP_X=${2:?}; shift 2 ;;
        -h|--help) sed -n '2,30p' "$0"; exit 0 ;;
        *) echo "opcion desconocida: $1" >&2; exit 2 ;;
    esac
done

DIR=$(cd "$(dirname "$0")/.." && pwd)
[ -f "$PPM" ] || { echo "no existe el PPM: $PPM" >&2; exit 2; }
[ -f "$ORACULO" ] || { echo "no existe el oraculo: $ORACULO" >&2; \
    echo "genera uno con tools/oraculo_menu.sh y elige el menu" >&2; exit 2; }
OUT_DIR=${OUT_DIR:-$(dirname "$PPM")}
mkdir -p "$OUT_DIR"

# Geometria del PPM sin depender de Pillow.
python3 - "$PPM" <<'PY' || exit 2
import sys
path = sys.argv[1]
data = open(path, "rb").read()
if not data.startswith(b"P6"):
    print("error: %s no es PPM P6" % path, file=sys.stderr)
    sys.exit(2)
i, n, toks = 0, len(data), []
while len(toks) < 4 and i < n:
    while i < n and data[i] in b" \t\r\n":
        i += 1
    if i < n and data[i:i+1] == b"#":
        while i < n and data[i] not in b"\r\n":
            i += 1
        continue
    s = i
    while i < n and data[i] not in b" \t\r\n":
        i += 1
    toks.append(data[s:i])
try:
    w, h, maxval = int(toks[1]), int(toks[2]), int(toks[3])
except (IndexError, ValueError):
    print("error: cabecera PPM invalida", file=sys.stderr)
    sys.exit(2)
if (w, h) != (512, 272):
    print("error: PPM %dx%d, el gate exige 512x272" % (w, h), file=sys.stderr)
    sys.exit(2)
if maxval != 255:
    print("error: PPM con maxval=%d, se exige 255" % maxval, file=sys.stderr)
    sys.exit(2)
pos = i + (2 if data[i:i+2] == b"\r\n" else 1)
need = w * h * 3
if len(data) - pos < need:
    print("error: PPM truncado (%d de %d bytes de pixeles)"
          % (len(data) - pos, need), file=sys.stderr)
    sys.exit(2)
print("PPM ok: %dx%d P6 maxval=255 pixeles=%d" % (w, h, len(data) - pos))
PY

echo "PPM    $PPM  sha256=$(sha256sum "$PPM" | cut -d' ' -f1)"
echo "oraculo $ORACULO  sha256=$(sha256sum "$ORACULO" | cut -d' ' -f1)"
echo "criterio tol=$TOL max-frac=$MAX_FRAC max-mean=$MAX_MEAN crop-x=$CROP_X"

LOG="$OUT_DIR/diff.log"
DIFF="$OUT_DIR/diff.png"
python3 "$DIR/tools/diff_frames.py" "$PPM" "$ORACULO" \
    --fit crop --crop-x "$CROP_X" \
    --tol "$TOL" --max-frac "$MAX_FRAC" --max-mean "$MAX_MEAN" \
    --out "$DIFF" > "$LOG" 2>&1
RC=$?
cat "$LOG"
echo "$RC" > "$OUT_DIR/diff.exit"
echo "salida diff_frames=$RC  log=$LOG  png=$DIFF"
if [ "$RC" -eq 2 ]; then
    echo "FALLA: frame sin contenido real (negro/uniforme) o entrada invalida" >&2
elif [ "$RC" -eq 1 ]; then
    echo "FALLA: diferencias por encima del umbral (tol=$TOL max-frac=$MAX_FRAC max-mean=$MAX_MEAN)" >&2
else
    echo "PASA: frame comparable al oraculo"
fi
exit "$RC"

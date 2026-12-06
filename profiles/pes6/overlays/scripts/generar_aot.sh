#!/usr/bin/env bash
# Genera AOT por overlay (psp_recomp --auto) y el registro de carga.
#
# Uso:
#   profiles/pes6/overlays/scripts/generar_aot.sh [overlay]
#
#   Sin argumento: todos los modulos con codigo. Es largo (game.ovl solo ya
#   tarda varios minutos en el analisis y mas en compilar).
#   Con argumento: solo ese modulo, p. ej. bootset.ovl, title.ovl, select.ovl.
#
# Salida: profiles/pes6/overlays/generated/<slug>/ (ignorado por git) y
#         generated/registro_overlays.{hpp,cpp,json}.
# Requiere: assets/pes6_over.afs, assets/pes6_EBOOT.ELF y
#           build/psprecomp/psp_recomp.
set -euo pipefail
cd "$(dirname "$0")/../../../.." || exit 1

AFS=${AFS:-assets/pes6_over.afs}
SPAN=${SPAN:-0x20000}
OVL=${1:-}
OUT=profiles/pes6/overlays/generated
BIN=${PSP_RECOMP:-build/psprecomp/psp_recomp}

[ -f "$AFS" ] || { echo "falta $AFS" >&2; exit 1; }
[ -x "$BIN" ] || { echo "falta $BIN: compila psp_recomp" >&2; exit 1; }

INT=""
if command -v taskset >/dev/null; then
    INT="taskset -c 0-3"
fi

if [ -n "$OVL" ]; then
    # Un solo modulo: no pisar analysis/ovl con un index parcial.
    TMP=$(mktemp -d "${TMPDIR:-${PREFIX:-/tmp}}/pes6ovl.XXXXXX")
    trap 'rm -rf "$TMP"' EXIT
    SALIDA=$TMP
    EXTRA=(--solo "$OVL")
else
    SALIDA=analysis/ovl
    EXTRA=()
fi

# SEMILLAS=main: solo load + destinos del EBOOT (mucho mas rapido en game.ovl;
# cobertura menor). Sin variable: todas las funciones heuristicas.
if [ "${SEMILLAS:-}" = "main" ]; then
    EXTRA+=(--semillas-main)
fi

$INT nice -n 19 python3 tools/extraer_overlays.py \
    --afs "$AFS" -o "$SALIDA" \
    --generar-aot "$OUT" --psp-recomp "$BIN" --span "$SPAN" \
    "${EXTRA[@]}"

echo "AOT -> $OUT"

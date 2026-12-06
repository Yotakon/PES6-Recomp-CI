#!/usr/bin/env bash
# Genera AOT por overlay (psp_recomp --auto) y el registro de carga.
#
# Uso:
#   profiles/pes6/overlays/scripts/generar_aot.sh [overlay]
#
#   Sin argumento: todos los modulos con codigo (23 de los 36 del TOC; el resto
#   son datos/heap). Es largo (game.ovl solo ya tarda varios minutos).
#   Con argumento: solo ese modulo, p. ej. bootset.ovl, title.ovl, select.ovl.
#
# Salida: profiles/pes6/overlays/generated/<slug>/ (ignorado por git),
#         generated/registro_overlays.{hpp,cpp} y generated/registro_overlays.json
#         (manifiesto: modulos esperados, generados, faltantes y fallos).
# Requiere: assets/pes6_over.afs, assets/pes6_EBOOT.ELF y
#           build/psprecomp/psp_recomp.
#
# Variables:
#   AFS                     ruta del over.afs (assets/pes6_over.afs)
#   SPAN                    tamano de unidad de psp_recomp (0x20000)
#   SEMILLAS=main           TODOS los modulos con semillas reducidas (rapido)
#   OVL_SEMILLAS_MAIN       modulos grandes con semillas reducidas
#                           (por defecto vacio = cobertura total; p. ej.
#                           "game.ovl" si el paso se pasa de tiempo)
#   OVL_PERMITIR_FALTANTES=1 no falla si un modulo no se genera (solo depuracion)
#
# Verifica el conteo: exige que todos los modulos con codigo del .afs hayan
# quedado generados y deja el manifiesto para que CI lo compruebe.
set -euo pipefail
cd "$(dirname "$0")/../../../.." || exit 1

AFS=${AFS:-assets/pes6_over.afs}
SPAN=${SPAN:-0x20000}
OVL=${1:-}
OUT=profiles/pes6/overlays/generated
BIN=${PSP_RECOMP:-build/psprecomp/psp_recomp}
SEMILLAS_MAIN_OVL=${OVL_SEMILLAS_MAIN-}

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

# SEMILLAS=main: todos con load + destinos del EBOOT (mucho mas rapido).
# OVL_SEMILLAS_MAIN: solo los modulos grandes (por defecto game.ovl).
if [ "${SEMILLAS:-}" = "main" ]; then
    EXTRA+=(--semillas-main)
elif [ -n "$SEMILLAS_MAIN_OVL" ]; then
    EXTRA+=(--semillas-main-overlays "$SEMILLAS_MAIN_OVL")
fi
if [ "${OVL_PERMITIR_FALTANTES:-}" = "1" ]; then
    EXTRA+=(--permitir-faltantes)
fi

INICIO=${SECONDS:-0}
$INT nice -n 19 python3 tools/extraer_overlays.py \
    --afs "$AFS" -o "$SALIDA" \
    --generar-aot "$OUT" --psp-recomp "$BIN" --span "$SPAN" \
    "${EXTRA[@]}"

if command -v python3 >/dev/null && [ -f "$OUT/registro_overlays.json" ]; then
    python3 - "$OUT/registro_overlays.json" "${SECONDS:-0}" "$INICIO" <<'PY'
import json, sys
m = json.load(open(sys.argv[1]))
dur = int(sys.argv[2]) - int(sys.argv[3])
print("[ovl] resumen: %d/%d modulos, %d unidades, %d s"
      % (m["generados"], m["modulos_codigo"], m["unidades"], dur))
if m["faltantes"]:
    print("[ovl] faltantes: %s" % ", ".join(m["faltantes"]))
PY
fi

echo "AOT -> $OUT"

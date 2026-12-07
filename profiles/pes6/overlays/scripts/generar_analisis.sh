#!/usr/bin/env bash
# Refresca el analisis de overlays y copia los resumenes al perfil.
#
# Uso: profiles/pes6/overlays/scripts/generar_analisis.sh [over.afs]
#
# Deja los artefactos completos en analysis/ovl/ (ELF por modulo, funciones,
# llamadas, destinos del EBOOT) y los CSV de consulta en
# profiles/pes6/overlays/analysis/pes6_ovl_*.
set -euo pipefail
cd "$(dirname "$0")/../../../.." || exit 1

AFS=${1:-assets/pes6_over.afs}
[ -f "$AFS" ] || { echo "falta $AFS" >&2; exit 1; }

python3 tools/extraer_overlays.py --afs "$AFS" -o analysis/ovl

DEST=profiles/pes6/overlays/analysis
mkdir -p "$DEST"
cp analysis/ovl/index.csv "$DEST/pes6_ovl_modules.csv"
cp analysis/ovl/main_a_ovl.csv "$DEST/pes6_ovl_targets.csv"
echo "resumenes -> $DEST"
echo "mapa completo y llamadas -> analysis/ovl/{funciones.csv,llamadas_cruzadas.csv}"

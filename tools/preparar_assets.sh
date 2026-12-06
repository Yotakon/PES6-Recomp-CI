#!/usr/bin/env bash
# Prepara assets/ para ejecutar el port con la ISO PAL (ULES00476).
#
# Uso: ./preparar_assets.sh ISO_DIR assets_dir [--sin-texto]
#
# Extrae 0_sound.afs, e_text.afs, pes6.pmf y over.afs de PSP_GAME/USRDIR.
# 0_text.afs (673 MB) se enlaza desde ~/pes6data/psp_0_text.afs si existe; si no,
# se extrae de la ISO. El ELF descifrado se copia aparte con descifrar_eboot.sh.
set -euo pipefail
cd "$(dirname "$0")/.." || exit 1

ISO=${1:?falta la ISO o su carpeta}
DEST=${2:-assets}
SIN_TEXTO=${3:-}

mkdir -p "$DEST"
ISO_FILE=$ISO
if [ -d "$ISO" ]; then
    ISO_FILE=$(find "$ISO" -maxdepth 1 -iname '*.iso' | head -1)
fi
[ -f "$ISO_FILE" ] || { echo "no se encontro una ISO en $ISO" >&2; exit 1; }

U=PSP_GAME/USRDIR
for f in 0_sound.afs e_text.afs pes6.pmf; do
    echo "extrayendo $f"
    ./tools/extraer_iso.py "$ISO_FILE" --extraer "$U/$f" -o "$DEST/$f"
done
echo "extrayendo over.afs"
./tools/extraer_iso.py "$ISO_FILE" --extraer "$U/over.afs" -o "$DEST/pes6_over.afs"

if [ -z "$SIN_TEXTO" ]; then
    if [ -f "$HOME/pes6data/psp_0_text.afs" ]; then
        ln -sf "$HOME/pes6data/psp_0_text.afs" "$DEST/0_text.afs"
        echo "0_text.afs -> ~/pes6data/psp_0_text.afs"
    else
        echo "extrayendo 0_text.afs (673 MB)"
        ./tools/extraer_iso.py "$ISO_FILE" --extraer "$U/0_text.afs" -o "$DEST/0_text.afs"
    fi
fi

# El juego abre "over.afs" por nombre.
ln -sf pes6_over.afs "$DEST/over.afs"
ls -lh "$DEST" | head -12

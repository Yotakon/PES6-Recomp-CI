#!/usr/bin/env bash
# Descifra el EBOOT.BIN (~PSP) de PES 6 PSP y lo deja como ELF.
#
# Uso: ./descifrar_eboot.sh EBOOT.BIN salida.ELF
#
# Compila pspdecrypt (John-K) en un directorio temporal si no esta ya, y lo usa.
# El ELF resultante es codigo del juego: NO se sube al repositorio.
set -euo pipefail

if [ $# -ne 2 ]; then
    sed -n '2,8p' "$0" | sed 's/^# \{0,1\}//'
    exit 2
fi
ENTRADA=$1
SALIDA=$2
[ -f "$ENTRADA" ] || { echo "no existe: $ENTRADA" >&2; exit 1; }

TMP=${TMPDIR:-$PREFIX/tmp}/pes6recomp-pspdecrypt
if [ ! -x "$TMP/pspdecrypt" ]; then
    mkdir -p "$TMP"
    if [ ! -d "$TMP/src/.git" ]; then
        git clone --depth 1 https://github.com/John-K/pspdecrypt.git "$TMP/src"
    fi
    ( cd "$TMP/src" && make -j2 >/dev/null )
    cp "$TMP/src/pspdecrypt" "$TMP/pspdecrypt"
fi

"$TMP/pspdecrypt" -o "$SALIDA" "$ENTRADA"
case "$(head -c4 "$SALIDA")" in
    $'\x7fELF') echo "OK: $SALIDA"
                python3 "$(dirname "$0")/elf_info.py" "$SALIDA" ;;
    *) echo "ERROR: la salida no es un ELF" >&2; exit 1 ;;
esac

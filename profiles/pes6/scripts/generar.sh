#!/usr/bin/env bash
# Genera el corpus AOT del perfil desde el ELF descifrado.
# Uso: profiles/pes6/scripts/generar.sh [ELF]
set -euo pipefail
cd "$(dirname "$0")/../../.."
ELF=${1:-assets/pes6_EBOOT.ELF}
BIN=build/psprecomp/psp_recomp
[ -x "$BIN" ] || { echo "compila antes el framework: cmake -S third_party/PSPRecomp -B build/psprecomp && ninja -C build/psprecomp psp_recomp" >&2; exit 1; }
mkdir -p profiles/pes6/generated
"$BIN" "$ELF" --auto profiles/pes6/generated 0x08804000
echo "unidades: $(ls profiles/pes6/generated/*.cpp | wc -l)"

#!/usr/bin/env bash
# Traza de referencia: ejecuta PES 6 en PPSSPPHeadless y guarda su log de HLE.
#
# Uso: oraculo_trazas.sh PPSSPPHeadless ISO [SEGUNDOS_EMULADOS] [DIR_SALIDA]
#
# El binario esta en la rama PPSSPP-test (x86_64) y PPSSPP-test-aarch64 de
# Yotakon/PES-PSP. Deja ref.log (llamadas HLE con hilo y argumentos), una
# captura de pantalla cada 5 s y ref_resumen.txt con las funciones llamadas.
# Despues: tools/comparar_trazas.py DIR/ref.log PES6Recomp_log.txt
set -eu
PP=${1:?PPSSPPHeadless}
ISO=${2:?ISO}
SEG=${3:-30}
OUT=${4:-build/evidencia/oraculo_trazas}
mkdir -p "$OUT"
shots=""
for t in $(seq 5 5 "$SEG"); do shots="$shots,$t:$OUT/s$t.png"; done
timeout $((SEG * 8 + 60)) "$PP" --graphics=software --cpu=interpreter -v --log \
    --timeout-emulated="$SEG" --timeout-wall=$((SEG * 6 + 30)) \
    --screenshot-at="${shots#,}" "$ISO" > "$OUT/ref.log" 2>&1 || true
grep -oE '\]: \S+ (-?[0-9A-Fa-f]+=)?_?_?sce[A-Za-z0-9_]+\(' "$OUT/ref.log" \
    | sed -E 's/.*=?(_?_?sce[A-Za-z0-9_]+)\($/\1/' | sort | uniq -c | sort -rn \
    > "$OUT/ref_resumen.txt"
echo "$OUT/ref.log: $(wc -l < "$OUT/ref.log") lineas; $(wc -l < "$OUT/ref_resumen.txt") funciones"

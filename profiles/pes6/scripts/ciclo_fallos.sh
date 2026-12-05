#!/usr/bin/env bash
# Ciclo automatico de fallos: ejecuta, acumula pcs sin AOT, regenera y repite.
#
# Uso: ciclo_fallos.sh [ITERACIONES] [DESPACHOS]
#   ITERACIONES  4 por defecto
#   DESPACHOS    800000 por defecto
#
# Requiere assets/pes6_EBOOT.ELF y build/all/pes6/pes6_native ya compilado.
set -euo pipefail
cd "$(dirname "$0")/../../.." || exit 1

ITERS=${1:-4}
DISP=${2:-800000}
ELF=assets/pes6_EBOOT.ELF
BASE=profiles/pes6/analysis/pes6_functions_merge.csv
PROL=profiles/pes6/analysis/pes6_prologos_hueco.csv
FULL=profiles/pes6/analysis/pes6_functions_full.csv
FALLOS=profiles/pes6/analysis/pes6_fallos.csv
NUEVOS=build/pes6/misses.csv

[ -f "$FALLOS" ] || echo "pc,last,ra,sp" > "$FALLOS"

for i in $(seq 1 "$ITERS"); do
    rm -f "$NUEVOS"
    PES6_MISSES="$NUEVOS" timeout 120 ./build/all/pes6/pes6_native "$ELF" --run "$DISP" \
        > build/pes6/ciclo_run.log 2>&1 || true
    tail -2 build/pes6/ciclo_run.log | sed "s/^/[iter $i] /"

    # acumular pcs nuevos (sin repetir)
    python3 - "$FALLOS" "$NUEVOS" <<'PY'
import csv, sys
acum, nuevos = sys.argv[1], sys.argv[2]
prev = {r["pc"] for r in csv.DictReader(open(acum))}
add = []
for r in csv.DictReader(open(nuevos)):
    if r["pc"] not in prev:
        prev.add(r["pc"])
        add.append(r)
with open(acum, "a", newline="") as fh:
    w = csv.DictWriter(fh, fieldnames=["pc", "last", "ra", "sp"])
    for r in add:
        w.writerow({k: r[k] for k in ("pc", "last", "ra", "sp")})
print(f"fallos nuevos: {len(add)}")
PY

    python3 tools/semillas_extra.py "$ELF" "$BASE" "$PROL" --misses "$FALLOS" -o "$FULL" | tail -1
    profiles/pes6/scripts/generar_aot.sh "$ELF" "$FULL" 300 >/dev/null 2>&1
    # Núcleos pequenos (0-3) y -j2: el build calienta menos; la RAM no es limite.
    while [ "$(cat /sys/class/thermal/thermal_zone0/temp 2>/dev/null || echo 0)" -gt 60000 ]; do
        sleep 20
    done
    nice -n 19 taskset -c 0-3 ninja -C build/all -j2 pes6_native >/dev/null 2>&1
    echo "[iter $i] corpus $(($(wc -l < "$FULL") - 1)) funciones"
    sleep 15
done

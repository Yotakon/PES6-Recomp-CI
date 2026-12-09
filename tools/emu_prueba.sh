#!/usr/bin/env bash
# Prueba del APK x86_64 en el emulador (lo lanza reactivecircus/android-emulator-runner).
# Entradas: APK=ruta, ASSETS=carpeta con 0_sound.afs etc., ELF=pes6_EBOOT.ELF,
#           GUION=fichero "ms mascara_hex" (opcional), ESPERA=segundos totales.
set -uo pipefail
PKG=com.yotakon.pes6recomp
OUT=${OUT:-emu_out}
ESPERA=${ESPERA:-120}
mkdir -p "$OUT"
adb wait-for-device
adb shell 'while [ "$(getprop sys.boot_completed)" != "1" ]; do sleep 1; done'
adb install -r -g "$APK" | tee "$OUT/install.txt"
adb shell appops set $PKG MANAGE_EXTERNAL_STORAGE allow
adb shell pm grant $PKG android.permission.READ_EXTERNAL_STORAGE 2>/dev/null || true
adb shell mkdir -p /sdcard/PES6Recomp/assets
for f in "$ASSETS"/*; do adb push "$f" /sdcard/PES6Recomp/assets/ >/dev/null; done
adb push "$ELF" /sdcard/PES6Recomp/assets/pes6_EBOOT.ELF >/dev/null
[ -n "${GUION:-}" ] && adb push "$GUION" /sdcard/PES6Recomp/pad_script.txt
[ -n "${ENTORNO:-}" ] && [ -s "$ENTORNO" ] && adb push "$ENTORNO" /sdcard/PES6Recomp/env.txt
adb shell ls -l /sdcard/PES6Recomp/assets | tee "$OUT/assets.txt"
# Quita el dialogo del sistema "Viewing full screen" para que las capturas
# muestren el juego y no el aviso de Android.
adb shell settings put secure immersive_mode_confirmations confirmed 2>/dev/null || true
adb shell am broadcast -a android.intent.action.CLOSE_SYSTEM_DIALOGS >/dev/null 2>&1 || true
adb logcat -c
adb shell am start -n $PKG/.GameActivity
adb logcat -v time > "$OUT/logcat.txt" 2>&1 &
LOGPID=$!
t=0
while [ $t -lt "$ESPERA" ]; do
  sleep 5; t=$((t+5))
  adb exec-out screencap -p > "$OUT/pantalla_$(printf %03d $t).png" 2>/dev/null || true
done
adb pull /sdcard/PES6Recomp/logs "$OUT/logs" || true
kill $LOGPID 2>/dev/null || true

# ---- resumen en el log del job (los artefactos no son legibles desde fuera) ----
echo "=================== RESUMEN ==================="
for f in "$OUT"/logs/*; do
  echo "----- $f (lineas: $(wc -l < "$f")) -----"
done
if [ -f "$OUT/logs/pes6.log" ]; then
  echo "----- pes6.log: hitos -----"
  grep -a "\[pad\]\|Parada\|parada\|\[miss\]\|modulo overlay\|PC sin recompilar\|excepcion\|\[play\]" "$OUT/logs/pes6.log" | cut -c1-220 | head -60
  echo "----- pes6.log: GPU y video -----"
  grep -a "\[gpu\]\|\[mpeg\]\|sceMpeg\|pes6.pmf" "$OUT/logs/pes6.log" | cut -c1-200 | head -40
  echo "----- pes6.log: cadena de video (mpeg-trace, DmacMemcpy, SetFrameBuf fmt 3) -----"
  grep -a "\[mpeg-trace\]\|\[video\]\|\[env\]\|sin decoder real\|AvcStart\|psmf" "$OUT/logs/pes6.log" | cut -c1-220 | head -60
  echo "(origen de frames AvcDecode)"; grep -ao "src=[a-z]*" "$OUT/logs/pes6.log" | sort | uniq -c
  echo "----- pes6.log: ritmo -----"
  grep -a "\[fps\]" "$OUT/logs/pes6.log" | tail -20
  echo "----- pes6.log: ultimo estado de hilos -----"
  grep -a "\[seq\]   hilo\|hilo [0-9]* pc=" "$OUT/logs/pes6.log" | tail -14 | cut -c1-200
  echo "----- pes6.log: eventos (sin ruido) -----"
  grep -av "hle-ini\|hle-traza\|\[kt\] \|\[ge\] enqueue\|hle-cuentas\|\[seq\]   hilo\|audio\] AAudio sin" "$OUT/logs/pes6.log" | cut -c1-220 | tail -40
fi
for f in "$OUT"/logs/pes6_app.log "$OUT"/logs/PES6Recomp_log.txt; do
  [ -f "$f" ] && { echo "----- $f (cola) -----"; grep -a "estado:\|Parada\|parada\|crash\|EXCEP" "$f" | grep -av "Extrayendo" | tail -15 | cut -c1-220; }
done
echo "----- logcat: errores del juego -----"
grep -a "F DEBUG\|SIGSEGV\|SIGABRT\|AndroidRuntime\|pes6\|PES6\|SDL\|vulkan\|Vulkan" "$OUT/logcat.txt" | grep -av "I ActivityManager\|W InputManager" | tail -60 | cut -c1-240
echo "----- capturas -----"
python3 -m pip install -q pillow 2>&1 | tail -1
python3 - "$OUT" <<'PY'
import glob, sys
from PIL import Image
for p in sorted(glob.glob(sys.argv[1] + "/pantalla_*.png")):
    im = Image.open(p).convert("L")
    w, h = im.size
    px = im.resize((96, 40))
    d = list(px.getdata())
    claros = sum(1 for v in d if v > 40) * 100 // len(d)
    print("%s %dx%d pixeles>40: %d%%" % (p.split("/")[-1], w, h, claros))
def ascii_art(path):
    im = Image.open(path).convert("L").resize((96, 30))
    chars = " .:-=+*#%@"
    for y in range(30):
        print("".join(chars[im.getpixel((x, y)) * 9 // 255] for x in range(96)))
for q in (sorted(glob.glob(sys.argv[1] + "/pantalla_*.png"))[1::4])[:4]:
    print("ASCII", q.split("/")[-1]); ascii_art(q)
last = sorted(glob.glob(sys.argv[1] + "/pantalla_*.png"))
for p in (last[3:4] + last[-1:]):
    im = Image.open(p).convert("L")
    w, h = im.size
    c = im.resize((110, 36))
    ramp = " .:-=+*#%@"
    print("ASCII", p.split("/")[-1])
    for y in range(36):
        print("".join(ramp[min(9, c.getpixel((x, y)) * 10 // 256)] for x in range(110)))
PY

# --- Rendimiento: fps y etapas desde logcat (PES6_PERF=1 en la app) ---
grep -a "\[perf\]" "$OUT/logcat.txt" > "$OUT/perf.txt" 2>/dev/null || true
if [ -s "$OUT/perf.txt" ]; then
  awk '
    /\[perf\]/ {
      for (i = 1; i <= NF; i++) { split($i, kv, "="); if (kv[1] == "fps") fps = kv[2] }
      n++; s += fps; if (n == 1 || fps < m) m = fps
    }
    END { if (n) printf "fps medio=%.1f  fps minimo=%.1f  muestras=%d\n", s / n, m, n }
  ' "$OUT/perf.txt" | tee "$OUT/fps.txt"
  if [ -n "${FPS_MIN:-}" ]; then
    MEDIA=$(awk -F'[= ]' '{print $3}' "$OUT/fps.txt")
    awk -v m="$MEDIA" -v min="$FPS_MIN" 'BEGIN { exit (m + 0 >= min + 0) ? 0 : 1 }' || {
      echo "FALLO: fps medio $MEDIA < minimo $FPS_MIN" >&2
      exit 1
    }
  fi
else
  echo "sin lineas [perf] en logcat (PES6_PERF no activo)" | tee "$OUT/fps.txt"
fi

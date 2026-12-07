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
adb shell ls -l /sdcard/PES6Recomp/assets | tee "$OUT/assets.txt"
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

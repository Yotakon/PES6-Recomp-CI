#!/usr/bin/env bash
set -uo pipefail
PKG=com.pes6port
D=/sdcard/Android/data/$PKG/files
adb wait-for-device
adb shell 'while [ "$(getprop sys.boot_completed)" != "1" ]; do sleep 1; done'
adb shell getprop ro.hardware.vulkan; adb shell getprop ro.hardware.egl
adb install -r -g "$WS/fork/build/android/pes6port.apk" || exit 1
adb shell mkdir -p $D
adb push "$WS/fork/build/EBOOT.elf" $D/EBOOT.elf >/dev/null
adb push "$WS/fork/data/pes6.iso" $D/pes6.iso >/dev/null
adb push /tmp/env.txt $D/env.txt
[ -s /tmp/settings.txt ] && adb push /tmp/settings.txt $D/settings.txt
adb shell ls -l $D
adb logcat -c
adb logcat -v time > /tmp/logcat.txt 2>&1 &
adb shell settings put secure immersive_mode_confirmations confirmed >/dev/null 2>&1 || true
adb shell am start -n $PKG/android.app.NativeActivity
mkdir -p /tmp/shots; t=0
while [ $t -lt "$ESPERA" ]; do
  sleep 10; t=$((t+10))
  adb shell am broadcast -a android.intent.action.CLOSE_SYSTEM_DIALOGS >/dev/null 2>&1 || true
  adb exec-out screencap -p > /tmp/shots/s_$(printf %03d $t).png 2>/dev/null || true
done
echo "=== logcat (juego/vulkan/crash) ==="
grep -a "ge_vk\|ge:\|pes6\|PES6\|Vulkan\|vulkan\|F DEBUG\|SIGSEGV\|SIGABRT\|FATAL\|\[fps\]\|\[gl\]" /tmp/logcat.txt | cut -c1-260 | head -150
echo "=== ficheros del juego ==="
adb shell "ls -la $D $D/logs 2>/dev/null" | head -30
for f in $(adb shell "ls $D/*.log $D/logs/*.log 2>/dev/null" | tr -d '\r'); do echo "--- $f"; adb shell "tail -n 40 $f" | cut -c1-220; done
echo "=== crash completo ==="
grep -a "F DEBUG\|F libc\|Abort message" /tmp/logcat.txt | cut -c1-300 | head -60
echo "=== simbolos ==="
SYM=$(ls "$ANDROID_NDK_HOME"/toolchains/llvm/prebuilt/*/bin/llvm-symbolizer | head -1)
grep -a "libpes6.so" /tmp/logcat.txt | grep -a " pc " | sed 's/.* pc \([0-9a-f]*\) .*/\1/' | head -40 | while read a; do "$SYM" --obj="$WS/fork/runtime/android/build/libpes6.so" --functions=short --inlines "0x$a" | head -3 | tr '\n' ' '; echo; done
echo "=== tail ==="; tail -30 /tmp/logcat.txt | cut -c1-240
python3 - <<'PY'
import glob
from PIL import Image
for p in sorted(glob.glob('/tmp/shots/*.png')):
    im = Image.open(p).convert('L').resize((96,40)); px=list(im.getdata())
    m=sum(px)/len(px); v=sum((x-m)**2 for x in px)/len(px)
    print(p.split('/')[-1], 'media=%.0f var=%.0f'%(m,v))
PY

echo "=== capturas (base64 jpeg) ==="
python3 - <<'PY2'
import glob, io, base64
from PIL import Image
ps = sorted(glob.glob('/tmp/shots/*.png'))
for p in ps[3::2][:10]:
    im = Image.open(p).convert('RGB'); im.thumbnail((800, 800))
    b = io.BytesIO(); im.save(b, 'JPEG', quality=72)
    print('SHOT_BEGIN', p.split('/')[-1]); print(base64.b64encode(b.getvalue()).decode()); print('SHOT_END')
PY2

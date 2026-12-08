#!/usr/bin/env python3
"""Resume un log de PPSSPPHeadless (oraculo) para el port.

Uso:
    resumen_oraculo.py ref.log [--out resumen.json]

Extrae, sin cargar el log entero en memoria:
  * llamadas HLE por funcion (nombre y contador),
  * rutas abiertas con sceIoOpen (incluidas las `sce_lbn...`),
  * primera/ultima marca de tiempo y contador de eventos clave
    (sceMpeg*, sceSas*, sceAudioOutput*, sceGeListEnqueue, sceDisplay*,
     sceCtrl*, sceUtilitySavedata*),
  * ids de semaforo/evento vistos en WaitSema/WaitEventFlag.

El log de PPSSPP tiene lineas del tipo:
  48:26:834 user_main I[sceUtility]: HLE/... sceUtilitySavedataInitStart(...)
  48:26:924 user_main W[Loader]: ... Reimporting ... sceMpegAvcDecode
"""
import argparse
import collections
import json
import re
import sys

FUNC_RE = re.compile(r"(?:zz_)?(sce[A-Za-z0-9_]+)\s*\(")
TIME_RE = re.compile(r"^(\d{1,3}:\d{2}:\d{3})")
OPEN_RE = re.compile(r'sceIoOpen\(\s*"?([^",)]+)')
WAITSEMA_RE = re.compile(r"sceKernelWaitSema\((\d+),")
WAITEVENT_RE = re.compile(r"sceKernelWaitEventFlag\((\d+),")
KEY_PREFIXES = (
    "sceMpeg", "sceSas", "sceAudio", "sceGe", "sceDisplay", "sceCtrl",
    "sceUtilitySavedata", "scePower", "sceUmd",
)


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("log")
    ap.add_argument("--out", help="escribe el resumen en JSON")
    args = ap.parse_args()

    counts = collections.Counter()
    opens = collections.Counter()
    key_first = {}
    key_last = {}
    key_count = collections.Counter()
    semas = collections.Counter()
    events = collections.Counter()
    total = 0

    with open(args.log, "r", encoding="utf-8", errors="replace") as fh:
        for line in fh:
            total += 1
            m = FUNC_RE.search(line)
            if m:
                name = m.group(1)
                counts[name] += 1
                tm = TIME_RE.match(line)
                stamp = tm.group(1) if tm else ""
                if name.startswith(KEY_PREFIXES):
                    key_count[name] += 1
                    if name not in key_first:
                        key_first[name] = stamp
                    key_last[name] = stamp
            mo = OPEN_RE.search(line)
            if mo:
                opens[mo.group(1)] += 1
            mw = WAITSEMA_RE.search(line)
            if mw:
                semas[mw.group(1)] += 1
            me = WAITEVENT_RE.search(line)
            if me:
                events[me.group(1)] += 1

    data = {
        "lineas": total,
        "funciones": dict(counts.most_common()),
        "io": dict(opens.most_common()),
        "clave": {
            name: {"cuenta": key_count[name], "primera": key_first[name],
                   "ultima": key_last[name]}
            for name in sorted(key_count)
        },
        "semaforos": dict(semas.most_common()),
        "eventflags": dict(events.most_common()),
    }
    if args.out:
        with open(args.out, "w", encoding="utf-8") as fh:
            json.dump(data, fh, indent=1, ensure_ascii=False)
        print(f"escrito {args.out} ({total} lineas, {len(counts)} funciones)")
        return 0

    print(f"lineas: {total}  funciones: {len(counts)}")
    print("\n== top funciones ==")
    for name, n in counts.most_common(25):
        print(f"{n:9d} {name}")
    print("\n== eventos clave (primera..ultima) ==")
    for name in sorted(key_count):
        print(f"{key_count[name]:9d} {name}  {key_first[name]}..{key_last[name]}")
    print("\n== io (top 15) ==")
    for path, n in opens.most_common(15):
        print(f"{n:6d} {path}")
    print("\n== semaforos (top 10) ==")
    for sid, n in semas.most_common(10):
        print(f"{n:6d} sema={sid}")
    return 0


if __name__ == "__main__":
    sys.exit(main())

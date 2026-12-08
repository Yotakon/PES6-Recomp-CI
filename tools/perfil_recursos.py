#!/usr/bin/env python3
"""Perfil de recursos del juego desde un log del oraculo (PPSSPP) o del port.

Uso:
  perfil_recursos.py LOG [--json]

Extrae del log, sin cargarlo entero en memoria:

  - duracion emulada (primera/ultima marca MM:SS:mmm);
  - `sceDisplaySetFrameBuf(addr, stride, fmt, sync)`: cuantas veces, direcciones
    distintas y en que region caen (RAM 0x08..., EDRAM 0x04...);
  - `sceGeListEnQueue(addr=.., stall=.., cbid=.., param=..)`: total, listas
    distintas, repeticiones, stall!=0 y cbids;
  - eventos de sincronizacion: DrawSync, WaitVblankStart(CB), WaitSema;
  - fps aproximados = vblank / duracion y listas por frame.

Sirve para comparar el oraculo con el port: números de referencia frente a lo
que hace nuestra ruta GE.
"""
import argparse
import collections
import json
import re
import sys

TIME_RE = re.compile(rb"^(\d{1,3}):(\d{2}):(\d{3})")
FB_RE = re.compile(rb"sceDisplaySetFrameBuf\(([0-9A-Fa-f]+),\s*(\d+),\s*(\d+),\s*(\d+)\)")
GE_RE = re.compile(rb"sceGeListEnQueue\(addr=([0-9A-Fa-f]+),\s*stall=([0-9A-Fa-f]+),"
                   rb"\s*cbid=([0-9A-Fa-f]+)")
COUNTERS = {
    "sceGeDrawSync": (rb"sceGeDrawSync\(", 1),
    "sceDisplayWaitVblankStartCB": (rb"sceDisplayWaitVblankStartCB", 1),
    "sceDisplayWaitVblankStart": (rb"sceDisplayWaitVblankStart\(", 1),
    "sceKernelWaitSema": (rb"sceKernelWaitSema\(", 1),
    "sceKernelSignalSema": (rb"sceKernelSignalSema\(", 1),
    "sceGeListSync": (rb"sceGeListSync\(", 1),
}


def to_ms(groups):
    m, s, ms = (int(g) for g in groups)
    return (m * 60 + s) * 1000 + ms


def region(addr):
    if 0x04000000 <= addr < 0x04400000:
        return "edram"
    if 0x08000000 <= addr < 0x0A000000:
        return "ram"
    if addr == 0:
        return "null"
    return "otro"


def main(argv=None):
    ap = argparse.ArgumentParser(description="Perfil de recursos desde log.")
    ap.add_argument("log")
    ap.add_argument("--json", action="store_true")
    args = ap.parse_args(argv)

    first = last = None
    fb_addrs = collections.Counter()
    fb_fmt = collections.Counter()
    fb_stride = collections.Counter()
    ge_addrs = collections.Counter()
    cbid = collections.Counter()
    stall_nonzero = 0
    counters = collections.Counter()
    lines = 0

    with open(args.log, "rb") as fh:
        for line in fh:
            lines += 1
            m = TIME_RE.match(line)
            if m:
                t = to_ms(m.groups())
                if first is None:
                    first = t
                last = t
            if b"sceGe" not in line and b"sceDisplay" not in line and \
               b"sceKernel" not in line:
                continue
            m = FB_RE.search(line)
            if m:
                addr = int(m.group(1), 16)
                fb_addrs[addr] += 1
                fb_stride[int(m.group(2))] += 1
                fb_fmt[int(m.group(3))] += 1
            m = GE_RE.search(line)
            if m:
                ge_addrs[int(m.group(1), 16)] += 1
                if int(m.group(2), 16) != 0:
                    stall_nonzero += 1
                cbid[m.group(3).decode()] += 1
            for name, (pattern, _) in COUNTERS.items():
                if re.search(pattern, line):
                    counters[name] += 1

    duration = ((last - first) / 1000.0) if (first is not None and last is not None) else 0.0
    enqueues = sum(ge_addrs.values())
    frames = max(counters["sceDisplayWaitVblankStartCB"]
                 + counters["sceDisplayWaitVblankStart"], 1)
    fb_regions = collections.Counter(region(a) for a in fb_addrs)

    report = {
        "log": args.log,
        "lines": lines,
        "duracion_s": round(duration, 1),
        "fps_aprox": round(frames / duration, 1) if duration else 0,
        "frames_vblank": frames,
        "setframebuf": {
            "llamadas": sum(fb_addrs.values()),
            "direcciones": {f"0x{a:08X}": n for a, n in fb_addrs.most_common(6)},
            "regiones": dict(fb_regions),
            "stride": dict(fb_stride.most_common(3)),
            "formato": dict(fb_fmt.most_common(3)),
        },
        "ge": {
            "enqueues": enqueues,
            "listas_distintas": len(ge_addrs),
            "listas_por_frame": round(enqueues / frames, 2) if frames else 0,
            "listas_por_segundo": round(enqueues / duration, 1) if duration else 0,
            "stall_no_cero": stall_nonzero,
            "cbids": dict(cbid),
            "top_listas": {f"0x{a:08X}": n for a, n in ge_addrs.most_common(5)},
            "regiones": dict(collections.Counter(region(a) for a in ge_addrs)),
        },
        "eventos": dict(counters),
    }

    if args.json:
        print(json.dumps(report, indent=1))
        return 0
    print("log %s: %d lineas, %.1f s emulados, %.1f fps" %
          (args.log, lines, duration, report["fps_aprox"]))
    fb = report["setframebuf"]
    print("SetFrameBuf: %d llamadas, %d direcciones (%s), stride %s, formato %s"
          % (fb["llamadas"], len(fb["direcciones"]), fb["regiones"],
             fb["stride"], fb["formato"]))
    g = report["ge"]
    print("GE: %d enqueues, %d listas distintas, %.2f/frame (%.1f/s), stall!=0 %d, "
          "cbids %s" % (g["enqueues"], g["listas_distintas"], g["listas_por_frame"],
                        g["listas_por_segundo"], g["stall_no_cero"], g["cbids"]))
    print("    regiones de lista: %s" % g["regiones"])
    print("    top: %s" % g["top_listas"])
    print("eventos: %s" % report["eventos"])
    return 0


if __name__ == "__main__":
    sys.exit(main())

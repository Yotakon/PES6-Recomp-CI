#!/usr/bin/env python3
"""Resumen de rendimiento del GE a partir de un log de texto del port.

Uso:
  informe_frames.py LOG [--json]

Lee un log con las lineas que dejan el port con `PES6_PERF=1` y el HLE del GE
(PES6_GE_RASTER_LOG, PES6_GE_TRACE...). No hace falta ninguna dependencia
externa: solo la libreria estandar de Python 3.

Lineas que entiende:

  [perf] fps=.. frame=..ms raster=..ms submit=..ms present=..ms cpuconv=..ms
         tex=..ms draws=.. tris=.. flushes=..
     una por segundo (ge_perf.cpp). Cada ventana es ~1 s, asi que
     frames_ventana = 1000 / frame_ms.

  [ge] enqueue id=.. list=0x.. stall=0x..        (tambien enqueue-head)
  [ge] raster id=.. list=0x.. fmt=.. stride=.. prims=.. tris=.. pixels=..
  [tex] addr=........ WxH ...                    (decodificacion de textura)
  [gpu] GE por GPU activo (xN) / no disponible / framebuffer GPU ...

Resumen que imprime:
  - fps medio, minimo y p50;
  - ms/frame por etapa (frame, raster, submit, present, cpuconv, tex) con
    media y p50 aproximado (mediana de la lista ordenada);
  - listas/frame (enqueue / frames estimados) y listas distintas;
  - draws y triangulos por frame si el log los trae (draws/flushes);
  - conteo de lineas [ge] raster, [tex] y [gpu].

El p50 es aproximado: mediana de la lista ordenada de muestras; con ventanas
de 1 s refleja el frame tipico, no el peor.
"""
import argparse
import json
import re
import sys

PERF_KV = re.compile(r"([A-Za-z_][A-Za-z0-9_]*)=(-?[0-9]+(?:\.[0-9]+)?)(?:ms)?")
ENQ_RE = re.compile(r"\[ge\] (enqueue(?:-head)?) id=\d+ list=0x([0-9A-Fa-f]+)")
RASTER_TAG = re.compile(r"\[ge\] raster\b")
TEX_TAG = re.compile(r"\[tex\]")
GPU_TAG = re.compile(r"\[gpu\]")

# Etapas que se resumen (nombre -> clave en la linea [perf]).
STAGES = ("frame", "raster", "submit", "present", "cpuconv", "tex")


def p50(values):
    """Mediana de la lista ordenada (p50 aproximado, sin interpolar)."""
    if not values:
        return None
    ordered = sorted(values)
    return ordered[len(ordered) // 2]


def mean(values):
    return sum(values) / len(values) if values else None


def read_log(path):
    perf = []           # dicts con las claves de cada linea [perf]
    enqueues = 0
    lists = set()
    ge_raster = 0
    raster_tris = 0
    tex_lines = 0
    tex_addrs = set()
    gpu_lines = []
    with open(path, "r", errors="replace") as handle:
        for line in handle:
            if "[perf]" in line:
                sample = {}
                for key, value in PERF_KV.findall(line):
                    try:
                        sample[key] = float(value)
                    except ValueError:
                        pass
                if sample:
                    perf.append(sample)
                continue
            match = ENQ_RE.search(line)
            if match:
                enqueues += 1
                lists.add(match.group(2).upper())
                continue
            if RASTER_TAG.search(line):
                ge_raster += 1
                tris = re.search(r"\btris=(\d+)", line)
                if tris:
                    raster_tris += int(tris.group(1))
                continue
            if TEX_TAG.search(line):
                tex_lines += 1
                addr = re.search(r"addr=([0-9A-Fa-f]{6,8})", line)
                if addr:
                    tex_addrs.add(addr.group(1).upper())
                continue
            if GPU_TAG.search(line):
                gpu_lines.append(line.strip())
    return {
        "perf": perf,
        "enqueues": enqueues,
        "lists": lists,
        "ge_raster": ge_raster,
        "raster_tris": raster_tris,
        "tex_lines": tex_lines,
        "tex_addrs": tex_addrs,
        "gpu_lines": gpu_lines,
    }


def summarize(data):
    perf = data["perf"]
    stages = {}
    for stage in STAGES:
        values = [s[stage] for s in perf if stage in s]
        if values:
            stages[stage] = {"mean": mean(values), "p50": p50(values),
                             "min": min(values), "max": max(values)}
    fps = [s["fps"] for s in perf if "fps" in s]
    # Una ventana [perf] es ~1 s: 1000/frame_ms estima sus frames.
    frames = sum(1000.0 / s["frame"] for s in perf
                 if s.get("frame", 0.0) > 0.0)
    draws = sum(s["draws"] for s in perf if "draws" in s)
    tris = sum(s["tris"] for s in perf if "tris" in s)
    flushes = sum(s["flushes"] for s in perf if "flushes" in s)
    return {
        "muestras": len(perf),
        "frames": frames,
        "fps_medio": mean(fps),
        "fps_min": min(fps) if fps else None,
        "fps_p50": p50(fps),
        "etapas": stages,
        "draws": draws,
        "tris": tris,
        "flushes": flushes,
        "draws_frame": draws / flushes if flushes > 0 else None,
        "tris_frame": tris / flushes if flushes > 0 else None,
        "listas_frame": (data["enqueues"] / frames) if frames > 0 else None,
        "enqueues": data["enqueues"],
        "listas": len(data["lists"]),
        "ge_raster": data["ge_raster"],
        "raster_tris": data["raster_tris"],
        "tex_lines": data["tex_lines"],
        "tex_distintas": len(data["tex_addrs"]),
        "gpu": data["gpu_lines"],
    }


def fmt(value, spec="%.2f"):
    return "-" if value is None else spec % value


def report(summary, path):
    print("log: %s" % path)
    if summary["muestras"] == 0:
        print("sin lineas [perf]: el log no trae el resumen de PES6_PERF=1")
    else:
        print("muestras [perf]: %d (ventana ~1 s cada una, frames estimados: %.0f)"
              % (summary["muestras"], summary["frames"]))
        print("fps: medio %s  minimo %s  p50 %s"
              % (fmt(summary["fps_medio"], "%.1f"), fmt(summary["fps_min"], "%.1f"),
                 fmt(summary["fps_p50"], "%.1f")))
        print("")
        print("ms/frame   media    p50     min     max")
        for stage in STAGES:
            stage_stats = summary["etapas"].get(stage)
            if stage_stats is None:
                continue
            print("%-9s %7s %7s %7s %7s"
                  % (stage, fmt(stage_stats["mean"]), fmt(stage_stats["p50"]),
                     fmt(stage_stats["min"]), fmt(stage_stats["max"])))
        if summary["draws_frame"] is not None:
            print("")
            print("draws/frame: %s  tris/frame: %s  (flushes=%d)"
                  % (fmt(summary["draws_frame"], "%.1f"),
                     fmt(summary["tris_frame"], "%.1f"), summary["flushes"]))
    if summary["enqueues"] > 0:
        print("listas: %d enqueue, %d distintas, %s/frame"
              % (summary["enqueues"], summary["listas"],
                 fmt(summary["listas_frame"])))
    if summary["ge_raster"] > 0:
        print("[ge] raster: %d lineas, %d triangulos"
              % (summary["ge_raster"], summary["raster_tris"]))
    if summary["tex_lines"] > 0:
        print("[tex]: %d lineas, %d direcciones distintas"
              % (summary["tex_lines"], summary["tex_distintas"]))
    if summary["gpu"]:
        print("[gpu]: %d lineas" % len(summary["gpu"]))
        for line in summary["gpu"][:6]:
            print("  " + line)
        if len(summary["gpu"]) > 6:
            print("  ... (%d mas)" % (len(summary["gpu"]) - 6))


def main(argv):
    parser = argparse.ArgumentParser(
        description="Resumen fps/etapas/listas de un log del port (PES6_PERF=1).",
        epilog="Ejemplo: PES6_PERF=1 ./pes6_native ... > log 2>&1; "
               "./tools/informe_frames.py log")
    parser.add_argument("log", help="log de texto con lineas [perf], [ge], [tex], [gpu]")
    parser.add_argument("--json", action="store_true",
                        help="imprime el resumen como JSON")
    args = parser.parse_args(argv)

    try:
        data = read_log(args.log)
    except OSError as error:
        print("no puedo leer %s: %s" % (args.log, error), file=sys.stderr)
        return 1
    summary = summarize(data)
    if args.json:
        out = {key: value for key, value in summary.items() if key != "gpu"}
        out["gpu"] = summary["gpu"]
        print(json.dumps(out, indent=2, ensure_ascii=False))
    else:
        report(summary, args.log)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))

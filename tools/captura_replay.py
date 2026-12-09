#!/usr/bin/env python3
"""Captura un frame real del oraculo para reproducirlo sin arrancar el juego.

Uso:
  captura_replay.py [--iso RUTA] [--out DIR] [--port N] [--espera S]

Lanza PPSSPPHeadless (unico permitido) con --log y --debugger-run, espera a que
el juego este en pantalla (por defecto en el menu), y vuelca:

  ram.bin    0x08800000-0x0A000000 (listas, vertices y texturas del menu)
  vram.bin   0x04000000-0x04200000 (EDRAM: framebuffers, texturas, listas GE)
  lists.txt  direcciones de sceGeListEnQueue de los ultimos segundos, en orden
  manifest.json  tiempos, tamano y hash

Con eso tools/ge_replay_frame reproduce el frame con nuestro raster/backend.
PPSSPP se para al terminar; el log completo queda en DIR/ppsspp.log.
"""
import argparse
import base64
import hashlib
import importlib.util
import json
import os
import re
import signal
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
PP = os.path.expanduser("~/pptest/PPSSPPHeadless-native/PPSSPPHeadless")

spec = importlib.util.spec_from_file_location("ws", os.path.join(HERE, "wsdbg_ppsspp.py"))
ws_mod = importlib.util.module_from_spec(spec)
spec.loader.exec_module(ws_mod)

CHUNK = 0x100000
ENQUEUE_RE = re.compile(rb"(\d{1,3}):(\d{2}):(\d{3}).*sceGeListEnQueue\(addr=([0-9a-f]+)")


def read_region(ws, base, size, path):
    with open(path, "wb") as fh:
        off = 0
        while off < size:
            n = min(CHUNK, size - off)
            data = ws_mod.read_bytes(ws, base + off, n)
            if len(data) != n:
                raise SystemExit("lectura corta en 0x%08X (%d/%d)" % (base + off, len(data), n))
            fh.write(data)
            off += n
    digest = hashlib.sha256(open(path, "rb").read()).hexdigest()[:16]
    return digest


def main(argv=None):
    ap = argparse.ArgumentParser(description="Captura frame para replay.")
    ap.add_argument("--iso", default=os.path.expanduser("~/pes6data/ULES00476.iso"))
    ap.add_argument("--out", default="build/evidencia/replay")
    ap.add_argument("--port", type=int, default=1246)
    ap.add_argument("--espera", type=float, default=40.0,
                    help="segundos de reloj antes de capturar (menu ~30-45)")
    ap.add_argument("--ventana", type=float, default=2.0,
                    help="segundos de log para el orden de listas")
    args = ap.parse_args(argv)

    os.makedirs(args.out, exist_ok=True)
    log_path = os.path.join(args.out, "ppsspp.log")
    log = open(log_path, "wb")
    proc = subprocess.Popen(["taskset", "-c", "0-3", "nice", "-n", "19", PP,
                             "--log", "--debugger-run", str(args.port), args.iso],
                            stdout=log, stderr=subprocess.STDOUT,
                            preexec_fn=os.setsid)
    try:
        ws = None
        for _ in range(40):
            time.sleep(1)
            try:
                ws = ws_mod.WS(args.port)
                break
            except Exception:
                continue
        if ws is None:
            raise SystemExit("el depurador no responde")
        print("esperando %.0f s y un sceDisplaySetFrameBuf..." % args.espera)
        time.sleep(args.espera)
        # Pausa determinista: en cuanto aparece un sceDisplaySetFrameBuf nuevo
        # en el log, se detiene la CPU (limite de frame) y se vuelca.
        offset = os.path.getsize(log_path)
        deadline = time.time() + 60
        seen_fb = False
        while time.time() < deadline:
            time.sleep(0.05)
            try:
                size = os.path.getsize(log_path)
            except OSError:
                continue
            if size <= offset:
                continue
            with open(log_path, "rb") as fh:
                fh.seek(offset)
                chunk = fh.read(size - offset)
            offset = size
            if b"sceDisplaySetFrameBuf(" in chunk:
                seen_fb = True
                break
        if not seen_fb:
            print("aviso: no se vio SetFrameBuf; se pausa igualmente")
        # CPU detenida en el limite de frame: memoria y captura son el mismo
        # instante (el volcado de 32 MB tarda segundos y si no, el juego avanza).
        ws_mod.pause_for_gpu(ws)
        # Imagen completa del guest: las texturas del menu estan en RAM alta
        # (0x099EC4C0 CLUT8 y 0x09C12DC0 CLUT4, esta ultima sobre los 32 MB).
        ram = read_region(ws, 0x08800000, 0x1800000, os.path.join(args.out, "ram.bin"))
        vram = read_region(ws, 0x04000000, 0x200000, os.path.join(args.out, "vram.bin"))
        # Referencia visual del mismo instante (la CPU sigue pausada).
        ws.send({"event": "gpu.buffer.renderColor", "type": "base64", "ticket": 901})
        msg, end = None, time.time() + 20
        while time.time() < end:
            m = ws.recv(timeout=1)
            if not m:
                continue
            if m.get("event") in ("gpu.buffer.renderColor", "error"):
                msg = m
                break
        ws_mod.resume_cpu(ws)
        if msg and msg.get("event") != "error":
            raw = base64.b64decode(msg.get("base64", ""))
            w, h = msg.get("width", 0), msg.get("height", 0)
            pixels = ws_mod.decode_frame(raw, msg.get("format", ""), w, h)
            try:
                from PIL import Image
                img = Image.frombytes("RGBA", (w, h), pixels)
                if msg.get("flipped"):
                    img = img.transpose(Image.FLIP_TOP_BOTTOM)
                img.save(os.path.join(args.out, "oraculo.png"))
                print("referencia: oraculo.png %dx%d" % (w, h))
            except ImportError:
                pass
        snapshot_time = time.time()
    finally:
        try:
            os.killpg(os.getpgid(proc.pid), signal.SIGTERM)
        except Exception:
            pass
        log.close()

    # Orden de listas en la ventana previa a la captura.
    entries = []
    with open(log_path, "rb") as fh:
        for line in fh:
            m = ENQUEUE_RE.search(line)
            if not m:
                continue
            t = int(m.group(1)) * 60 + int(m.group(2)) + int(m.group(3)) / 1000.0
            entries.append((t, m.group(4).decode()))
    if not entries:
        raise SystemExit("sin sceGeListEnQueue en el log")
    t_end = entries[-1][0]
    window = [a for t, a in entries if t >= t_end - args.ventana]
    # `lists.txt` lleva TODO el historial (el estado del GE es persistente: el
    # binding de textura de la fuente se fija antes de la ventana). `lists_win`
    # queda como la ventana corta para depurar.
    with open(os.path.join(args.out, "lists.txt"), "w") as fh:
        for _t, addr in entries:
            fh.write(addr + "\n")
    with open(os.path.join(args.out, "lists_win.txt"), "w") as fh:
        for addr in window:
            fh.write(addr + "\n")
    # Frame del limite: listas encoladas entre los dos ultimos SetFrameBuf.
    fb_times = []
    with open(log_path, "rb") as fh:
        for line in fh:
            if b"sceDisplaySetFrameBuf(" in line:
                m = re.match(rb"(\d{1,3}):(\d{2}):(\d{3})", line)
                if m:
                    fb_times.append(int(m.group(1)) * 60 + int(m.group(2)) +
                                    int(m.group(3)) / 1000.0)
    frame = []
    display = None
    if len(fb_times) >= 2:
        t0, t1 = fb_times[-2], fb_times[-1]
        frame = [a for t, a in entries if t0 < t <= t1]
    with open(os.path.join(args.out, "lists_frame.txt"), "w") as fh:
        for addr in frame:
            fh.write(addr + "\n")
    with open(log_path, "rb") as fh:
        for line in fh:
            m = re.search(rb"sceDisplaySetFrameBuf\(([0-9A-Fa-f]+),\s*(\d+),\s*(\d+)", line)
            if m:
                display = {"addr": m.group(1).decode(), "stride": int(m.group(2)),
                           "format": int(m.group(3))}
    manifest = {"ram": ram, "vram": vram, "listas": len(window),
                "listas_frame": len(frame), "display": display,
                "ventana_s": args.ventana, "espera_s": args.espera,
                "primera": window[0] if window else None,
                "ultima": window[-1] if window else None}
    json.dump(manifest, open(os.path.join(args.out, "manifest.json"), "w"), indent=1)
    print("capturado: %d listas en %.1f s -> %s" % (len(window), args.ventana, args.out))
    return 0


if __name__ == "__main__":
    sys.exit(main())

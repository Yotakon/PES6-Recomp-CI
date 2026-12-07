#!/usr/bin/env python3
"""Regenera los iconos del APK con un aro dorado perfectamente simetrico.

Toma el arte interior de `ic_launcher_foreground.png` (xxxhdpi, 432 px), lo
recentra y lo amplia hasta cubrir el aro original (cuyo grosor variaba segun el
lado), y dibuja un aro nuevo con un perfil radial: simetrico por construccion.

Uso: tools/generar_icono.py [--fuente ruta_foreground_432.png]
"""
import argparse
import math
from pathlib import Path

import numpy as np
from PIL import Image

RES = Path(__file__).resolve().parent.parent / "android/app/src/main/res"
SS = 4                      # supersampling
BASE = 432                  # foreground xxxhdpi
C = BASE * SS / 2.0         # centro (en px de supersampling)
R_OUT = 144.0 * SS          # radio exterior del medallon
R_ART = 124.0 * SS          # el arte llega hasta aqui; el aro cubre R_ART..R_OUT
SRC_R = R_ART               # sin zoom: el arte conserva su tamano original

# Perfil radial del aro: (fraccion del grosor desde el borde exterior, RGB)
THICK = (R_OUT - R_ART) / SS
PROFILE = [
    (0.00, (120, 74, 0)),
    (0.04, (176, 112, 0)),
    (0.10, (255, 205, 40)),
    (0.22, (255, 228, 96)),
    (0.38, (255, 196, 16)),
    (0.55, (226, 150, 0)),
    (0.72, (255, 214, 70)),
    (0.88, (190, 120, 0)),
    (1.00, (70, 42, 0)),
]


def ring_color(dist_from_outer):
    xs = [p[0] * THICK for p in PROFILE]
    out = []
    for ch in range(3):
        out.append(np.interp(dist_from_outer, xs, [p[1][ch] for p in PROFILE]))
    return np.stack(out, axis=-1)


def build(src_path):
    src = Image.open(src_path).convert("RGBA")
    big = src.resize((BASE * SS, BASE * SS), Image.LANCZOS)
    scale = R_ART / SRC_R
    n = int(round(BASE * SS * scale))
    scaled = big.resize((n, n), Image.LANCZOS)
    canvas = Image.new("RGBA", big.size, (0, 0, 0, 0))
    off = int(round(C - n / 2.0))
    canvas.alpha_composite(scaled, (off, off))
    art = np.array(canvas).astype(np.float64)

    h, w = art.shape[:2]
    yy, xx = np.mgrid[0:h, 0:w]
    d = np.hypot(xx + 0.5 - C, yy + 0.5 - C)

    # Arte solo dentro de R_ART + un solape bajo el aro
    out = np.zeros_like(art)
    inside = d <= R_ART + 2 * SS
    out[inside] = art[inside]
    out[inside, 3] = 255

    # Aro
    ring = (d > R_ART - 2 * SS) & (d <= R_OUT)
    col = ring_color((R_OUT - d[ring]) / SS)
    out[ring, :3] = col
    out[ring, 3] = 255
    # borde exterior con alfa suave (el supersampling lo antialiasa al reducir)
    out[d > R_OUT] = 0
    return Image.fromarray(out.clip(0, 255).astype(np.uint8), "RGBA")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--fuente", default=str(RES / "mipmap-xxxhdpi/ic_launcher_foreground.png"))
    ap.add_argument("--salida", default=str(RES))
    args = ap.parse_args()
    master = build(args.fuente)  # 1728x1728
    out = Path(args.salida)
    dens = {"mdpi": 1, "hdpi": 1.5, "xhdpi": 2, "xxhdpi": 3, "xxxhdpi": 4}
    box = (int(C - R_OUT), int(C - R_OUT), int(C + R_OUT), int(C + R_OUT))
    medal = master.crop(box)
    for name, f in dens.items():
        d = out / f"mipmap-{name}"
        d.mkdir(parents=True, exist_ok=True)
        fg = int(round(108 * f))
        master.resize((fg, fg), Image.LANCZOS).save(d / "ic_launcher_foreground.png")
        legacy = int(round(48 * f))
        m = medal.resize((legacy, legacy), Image.LANCZOS)
        m.save(d / "ic_launcher.png")
        m.save(d / "ic_launcher_round.png")


if __name__ == "__main__":
    main()

#!/usr/bin/env python3
"""Genera los iconos del APK a partir de tools/icono_fuente.png (1254 px).

La fuente no es un circulo perfecto (1239 px de ancho por 1210 de alto, centro
desplazado), asi que se mide el aro dorado, se corrige a circulo exacto, se
centra y se recorta con una mascara circular. El medallon ocupa 66/108 del
foreground adaptable (zona segura de Android), de modo que ninguna mascara del
launcher recorta el borde dorado.

Uso: tools/generar_icono.py [--fuente ruta.png] [--salida res/]
"""
import argparse
from pathlib import Path

import numpy as np
from PIL import Image

AQUI = Path(__file__).resolve().parent
RES = AQUI.parent / "android/app/src/main/res"
SS = 2                    # supersampling del maestro
MASTER = 432 * SS * 2     # 1728 px: foreground 108 dp a 16x
SAFE = 66.0 / 108.0       # diametro del medallon respecto al lienzo


def medir_aro(rgb):
    g = (rgb[:, :, 0] > 180) & (rgb[:, :, 1] > 120) & (rgb[:, :, 2] < 90)
    ys, xs = np.where(g)
    # Extremos robustos (percentiles) para ignorar destellos sueltos.
    x0, x1 = np.percentile(xs, [0.02, 99.98])
    y0, y1 = np.percentile(ys, [0.02, 99.98])
    return x0, x1, y0, y1


def construir(fuente):
    im = Image.open(fuente).convert("RGB")
    rgb = np.array(im)
    x0, x1, y0, y1 = medir_aro(rgb)
    cx, cy = (x0 + x1) / 2.0, (y0 + y1) / 2.0
    rx, ry = (x1 - x0) / 2.0, (y1 - y0) / 2.0
    print(f"aro: centro=({cx:.1f},{cy:.1f}) radio x={rx:.1f} y={ry:.1f}")

    diam = MASTER * SAFE
    sx = diam / (2 * rx)
    sy = diam / (2 * ry)  # corrige el aplastado vertical
    # Transformacion afin salida -> entrada: el centro del aro va al centro.
    c_out = MASTER / 2.0
    coef = (1 / sx, 0, cx - c_out / sx, 0, 1 / sy, cy - c_out / sy)
    out = im.transform((MASTER, MASTER), Image.AFFINE, coef, Image.BICUBIC,
                       fillcolor=(0, 0, 0))
    arr = np.array(out).astype(np.float64)
    yy, xx = np.mgrid[0:MASTER, 0:MASTER]
    d = np.hypot(xx + 0.5 - c_out, yy + 0.5 - c_out)
    r_mask = diam / 2.0 + 1.0 * (MASTER / 432)  # un pelo mas alla del borde del aro
    alpha = np.clip((r_mask - d) / 1.5 + 0.5, 0, 1)
    rgba = np.dstack([arr, alpha * 255.0]).clip(0, 255).astype(np.uint8)
    return Image.fromarray(rgba, "RGBA"), r_mask


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--fuente", default=str(AQUI / "icono_fuente.png"))
    ap.add_argument("--salida", default=str(RES))
    args = ap.parse_args()
    master, r_mask = construir(args.fuente)
    out = Path(args.salida)
    c = MASTER / 2.0
    medal = master.crop((int(round(c - r_mask)), int(round(c - r_mask)),
                         int(round(c + r_mask)), int(round(c + r_mask))))
    for name, f in {"mdpi": 1, "hdpi": 1.5, "xhdpi": 2, "xxhdpi": 3, "xxxhdpi": 4}.items():
        d = out / f"mipmap-{name}"
        d.mkdir(parents=True, exist_ok=True)
        fg = int(round(108 * f))
        master.resize((fg, fg), Image.LANCZOS).save(d / "ic_launcher_foreground.png")
        lg = int(round(48 * f))
        m = medal.resize((lg, lg), Image.LANCZOS)
        m.save(d / "ic_launcher.png")
        m.save(d / "ic_launcher_round.png")


if __name__ == "__main__":
    main()

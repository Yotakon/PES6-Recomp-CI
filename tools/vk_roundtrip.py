#!/usr/bin/env python3
"""Ida y vuelta por el backend Vulkan: PNG -> textura -> framebuffer -> PNG.

Uso:
  vk_roundtrip.py FOTO.png [--tool build/gecheck/ge_vk_smoke]
                            [--width 480] [--height 272]
                            [--outdir DIR] [--tol 0] [--max-frac 0.0]

Sube el PNG como textura, lo dibuja a pantalla completa, lee el framebuffer y
compara el resultado con el original usando tools/diff_frames.py. Si la ruta
Vulkan (textura, muestreo, render pass, copia) es correcta, la diferencia debe
ser 0.

Requiere Pillow. El binario sale de `ninja -C build/gecheck ge_vk_smoke`.
"""
import argparse
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))


def main(argv=None):
    ap = argparse.ArgumentParser(description="Roundtrip Vulkan de un PNG.")
    ap.add_argument("png")
    ap.add_argument("--tool", default=os.path.join(HERE, "..", "build", "gecheck",
                                                  "ge_vk_smoke"))
    ap.add_argument("--width", type=int, default=480)
    ap.add_argument("--height", type=int, default=272)
    ap.add_argument("--outdir", default=None)
    ap.add_argument("--tol", type=int, default=0)
    ap.add_argument("--max-frac", type=float, default=0.0)
    args = ap.parse_args(argv)

    try:
        from PIL import Image
    except ImportError:
        raise SystemExit("falta Pillow")

    outdir = args.outdir or os.path.join(os.path.dirname(os.path.abspath(args.png)),
                                        "vk_roundtrip")
    os.makedirs(outdir, exist_ok=True)
    img = Image.open(args.png).convert("RGBA")
    if img.size != (args.width, args.height):
        raise SystemExit("tamano %s != %dx%d" % (img.size, args.width, args.height))

    raw_in = os.path.join(outdir, "in.rgba")
    raw_out = os.path.join(outdir, "out.rgba")
    png_out = os.path.join(outdir, "out.png")
    open(raw_in, "wb").write(img.tobytes())

    tool = os.path.abspath(args.tool)
    if not os.path.exists(tool):
        raise SystemExit("falta %s (compila ge_vk_smoke)" % tool)
    run = subprocess.run([tool, raw_in, str(args.width), str(args.height), raw_out],
                         capture_output=True, text=True)
    sys.stdout.write(run.stdout)
    sys.stderr.write(run.stderr)
    if run.returncode != 0:
        return run.returncode

    data = open(raw_out, "rb").read()
    Image.frombytes("RGBA", (args.width, args.height), data).save(png_out)
    print("png ->", png_out)

    diff = subprocess.run([sys.executable, os.path.join(HERE, "diff_frames.py"),
                           args.png, png_out, "--tol", str(args.tol),
                           "--max-frac", str(args.max_frac)],
                          capture_output=True, text=True)
    sys.stdout.write(diff.stdout)
    sys.stderr.write(diff.stderr)
    return diff.returncode


if __name__ == "__main__":
    sys.exit(main())

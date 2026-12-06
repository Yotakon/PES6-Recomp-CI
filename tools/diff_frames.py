#!/usr/bin/env python3
"""Compara dos PNG del GE (port vs oraculo PPSSPP).

Uso:
  diff_frames.py A.png B.png [--tol 0] [--max-frac 0.01] [--out diff.png]

Salida: numero de pixeles distintos, fraccion y bounding box. Codigo de salida
0 si la fraccion de pixeles distintos <= --max-frac. Con --out escribe una
imagen de diferencias (rojo = distinto).

Pensado para validar el renderer contra el frame de referencia que deja
tools/oraculo_ge.sh en build/ge/oracle/frame.png.
"""
import argparse
import sys


def load(path):
    try:
        from PIL import Image
    except ImportError:
        raise SystemExit("falta Pillow: pip install pillow")
    return Image.open(path).convert("RGBA")


def main(argv=None):
    ap = argparse.ArgumentParser(description="Diff de frames del GE.")
    ap.add_argument("a")
    ap.add_argument("b")
    ap.add_argument("--tol", type=int, default=0, help="tolerancia por canal (0-255)")
    ap.add_argument("--max-frac", type=float, default=0.01,
                    help="fraccion maxima de pixeles distintos para exito")
    ap.add_argument("--out", help="PNG con la diferencia")
    args = ap.parse_args(argv)

    a, b = load(args.a), load(args.b)
    if a.size != b.size:
        print("tamanos distintos: %s vs %s" % (a.size, b.size), file=sys.stderr)
        return 2
    pa, pb = a.load(), b.load()
    w, h = a.size
    diff = 0
    x0, y0, x1, y1 = w, h, -1, -1
    out = load(args.a) if args.out else None
    po = out.load() if out else None
    for y in range(h):
        for x in range(w):
            ra, ga, ba, aa = pa[x, y]
            rb, gb, bb, ab = pb[x, y]
            if (abs(ra - rb) > args.tol or abs(ga - gb) > args.tol
                    or abs(ba - bb) > args.tol or abs(aa - ab) > args.tol):
                diff += 1
                if x < x0: x0 = x
                if y < y0: y0 = y
                if x > x1: x1 = x
                if y > y1: y1 = y
                if po:
                    po[x, y] = (255, 0, 0, 255)
    total = w * h
    frac = diff / total if total else 0.0
    print("%dx%d distintos=%d (%.3f%%)" % (w, h, diff, frac * 100.0))
    if diff:
        print("bbox x=%d..%d y=%d..%d" % (x0, x1, y0, y1))
    if out:
        out.save(args.out)
        print("diff ->", args.out)
    return 0 if frac <= args.max_frac else 1


if __name__ == "__main__":
    sys.exit(main())

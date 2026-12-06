#!/usr/bin/env python3
"""Compara el frame del port con el oraculo de PPSSPP (PPM o PNG).

Uso:
  diff_frames.py PORT.ppm ORACULO.png [opciones]

  A es el frame del port (normalmente PPM 512x272) y B el oraculo
  (PNG 480x272). Por defecto los tamanos deben coincidir; para el puerto actual
  se usa `--fit crop`, que recorta A a la zona visible de B (512 -> 480) sin
  reescalar ni tocar el oraculo.

Opciones:
  --tol N          tolerancia por canal RGB (por defecto 8; redondeo 5551/565)
  --max-frac F     fraccion maxima de pixeles distintos (por defecto 0.01)
  --max-mean M     diferencia media maxima por canal (por defecto sin limite)
  --fit MODO       none | crop | scale   (por defecto none)
  --crop-x N       columna de A que se convierte en x=0 al recortar (0)
  --uniform-frac F color dominante a partir del cual el frame esta vacio (0.999)
  --min-luma L     luminancia media minima para considerar contenido (2.0)
  --out diff.png   imagen de diferencias (rojo = canal supera --tol)
  --json           imprime un objeto JSON con todas las metricas

Salida:
  tamanos, color dominante y uniformidad de A y B, pixeles distintos con su
  fraccion, diferencia media/maxima por canal y bounding box de las diferencias.

Codigo de salida:
  0  pasa: fraccion <= --max-frac y media <= --max-mean (si se indica)
  1  falla por umbral de pixeles o de media
  2  no se puede comparar: formato/tamano, o un frame uniforme/negro (sin
     contenido real; un frame negro no cuenta como frame valido)

`--fit crop` solo recorta A (el port) al tamano de B (el oraculo). Nunca recorta
el oraculo ni reescala: el margen de 512-480 columnas es stride del framebuffer,
no geometria visible. `--fit scale` existe para diagnosticos, no para el gate.
"""
import argparse
import json
import sys


class Frame:
    __slots__ = ("w", "h", "rgb")

    def __init__(self, w, h, rgb):
        self.w = w
        self.h = h
        self.rgb = rgb

    def size(self):
        return (self.w, self.h)


def _ppm_tokens(data):
    """Tokens de cabecera PNM, saltando comentarios."""
    i, n = 0, len(data)
    while i < n:
        while i < n and data[i] in b" \t\r\n":
            i += 1
        if i < n and data[i:i + 1] == b"#":
            while i < n and data[i] not in b"\r\n":
                i += 1
            continue
        start = i
        while i < n and data[i] not in b" \t\r\n":
            i += 1
        if start == i:
            return
        yield data[start:i], i


def load_ppm(data):
    if not data.startswith(b"P6"):
        raise ValueError("no es un PPM P6")
    toks = _ppm_tokens(data)
    try:
        _magic, _ = next(toks)
        w_tok, _ = next(toks)
        h_tok, _ = next(toks)
        max_tok, pos = next(toks)
    except StopIteration:
        raise ValueError("cabecera PPM incompleta")
    w, h, maxval = int(w_tok), int(h_tok), int(max_tok)
    if w <= 0 or h <= 0:
        raise ValueError("tamano PPM invalido")
    if maxval != 255:
        raise ValueError("PPM con maxval=%d (solo se admite 255)" % maxval)
    # Tras maxval hay exactamente un separador (CRLF cuenta como uno).
    if data[pos:pos + 2] == b"\r\n":
        pos += 2
    elif pos < len(data):
        pos += 1
    need = w * h * 3
    pixel = data[pos:pos + need]
    if len(pixel) != need:
        raise ValueError("PPM truncado: %d de %d bytes de pixeles"
                         % (len(pixel), need))
    return Frame(w, h, pixel)


def load_png(path):
    try:
        from PIL import Image
    except ImportError:
        raise SystemExit("falta Pillow para leer PNG: pip install pillow")
    img = Image.open(path).convert("RGB")
    return Frame(img.width, img.height, img.tobytes())


def load_frame(path):
    with open(path, "rb") as fh:
        head = fh.read(2)
        fh.seek(0)
        data = fh.read()
    if head == b"P6":
        return load_ppm(data)
    return load_png(path)


def crop_frame(frame, w, h, x0=0, y0=0):
    if x0 < 0 or y0 < 0 or x0 + w > frame.w or y0 + h > frame.h:
        raise ValueError("recorte %dx%d en +%d+%d fuera de %dx%d"
                         % (w, h, x0, y0, frame.w, frame.h))
    if x0 == 0 and y0 == 0 and w == frame.w and h == frame.h:
        return frame
    out = bytearray(w * h * 3)
    src = frame.rgb
    for y in range(h):
        s = ((y + y0) * frame.w + x0) * 3
        d = y * w * 3
        out[d:d + w * 3] = src[s:s + w * 3]
    return Frame(w, h, bytes(out))


def scale_frame(frame, w, h):
    try:
        from PIL import Image
    except ImportError:
        raise SystemExit("falta Pillow para reescalar: pip install pillow")
    img = Image.frombytes("RGB", (frame.w, frame.h), frame.rgb)
    img = img.resize((w, h), Image.Resampling.BILINEAR)
    return Frame(w, h, img.tobytes())


def fit_to(a, b, mode, crop_x=0):
    """Ajusta A (port) al tamano de B (oraculo). Devuelve (A, nota)."""
    if a.size() == b.size():
        return a, "tamanos iguales"
    if mode == "none":
        raise ValueError("tamanos distintos: %dx%d vs %dx%d (usa --fit crop)"
                         % (a.w, a.h, b.w, b.h))
    if mode == "crop":
        if a.w < b.w or a.h < b.h:
            raise ValueError("no se puede recortar A (%dx%d) a B (%dx%d): A es "
                             "menor; revisa el orden de los argumentos"
                             % (a.w, a.h, b.w, b.h))
        out = crop_frame(a, b.w, b.h, crop_x, 0)
        return out, ("recorte %dx%d -> %dx%d (x=%d..%d, y=0..%d)"
                     % (a.w, a.h, b.w, b.h, crop_x, crop_x + b.w - 1, b.h - 1))
    if mode == "scale":
        out = scale_frame(a, b.w, b.h)
        return out, "reescalado %dx%d -> %dx%d (bilineal)" % (a.w, a.h, b.w, b.h)
    raise ValueError("modo de ajuste desconocido: %s" % mode)


def frame_info(frame):
    """Color dominante, uniformidad y luminancia media."""
    counts = {}
    total = frame.w * frame.h
    rgb = frame.rgb
    luma_sum = 0
    for i in range(0, total * 3, 3):
        r, g, b = rgb[i], rgb[i + 1], rgb[i + 2]
        key = (r << 16) | (g << 8) | b
        counts[key] = counts.get(key, 0) + 1
        luma_sum += 299 * r + 587 * g + 114 * b
    key, dom = max(counts.items(), key=lambda kv: kv[1])
    color = ((key >> 16) & 255, (key >> 8) & 255, key & 255)
    return {
        "colors": len(counts),
        "dominant": color,
        "dominant_pct": 100.0 * dom / total if total else 0.0,
        "mean_luma": luma_sum / (1000.0 * total) if total else 0.0,
    }


def content_reason(info, uniform_frac, min_luma):
    if info["dominant_pct"] / 100.0 >= uniform_frac:
        return "uniforme (%.1f%% del color %s)" % (
            info["dominant_pct"], info["dominant"])
    if info["mean_luma"] < min_luma:
        return "casi negro (luminancia media %.2f < %.2f)" % (
            info["mean_luma"], min_luma)
    return None


def compare(a, b, tol):
    total = a.w * a.h
    diff = 0
    sum_abs = 0
    max_diff = 0
    x0, y0, x1, y1 = a.w, a.h, -1, -1
    pa, pb = a.rgb, b.rgb
    for i in range(0, total * 3, 3):
        dr = pa[i] - pb[i]
        dg = pa[i + 1] - pb[i + 1]
        db = pa[i + 2] - pb[i + 2]
        if dr < 0: dr = -dr
        if dg < 0: dg = -dg
        if db < 0: db = -db
        sum_abs += dr + dg + db
        d = dr if dr >= dg else dg
        if db > d: d = db
        if d > max_diff: max_diff = d
        if d > tol:
            diff += 1
            p = i // 3
            x, y = p % a.w, p // a.w
            if x < x0: x0 = x
            if y < y0: y0 = y
            if x > x1: x1 = x
            if y > y1: y1 = y
    return {
        "pixels": total,
        "diff": diff,
        "frac": diff / total if total else 0.0,
        "mean_abs": sum_abs / (total * 3.0) if total else 0.0,
        "max_diff": max_diff,
        "bbox": [x0, y0, x1, y1] if diff else None,
    }


def make_diff_image(a, b, path, tol):
    try:
        from PIL import Image
    except ImportError:
        raise SystemExit("falta Pillow para escribir --out: pip install pillow")
    out = Image.frombytes("RGB", (a.w, a.h), a.rgb)
    px = out.load()
    pa, pb = a.rgb, b.rgb
    for y in range(a.h):
        base = y * a.w * 3
        for x in range(a.w):
            i = base + x * 3
            if (abs(pa[i] - pb[i]) > tol or
                    abs(pa[i + 1] - pb[i + 1]) > tol or
                    abs(pa[i + 2] - pb[i + 2]) > tol):
                px[x, y] = (255, 0, 0)
    out.save(path)


def main(argv=None):
    ap = argparse.ArgumentParser(
        description="Diff de frames del GE (port vs oraculo PPSSPP).",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog=__doc__)
    ap.add_argument("a", help="frame del port (PPM/PNG)")
    ap.add_argument("b", help="frame del oraculo (PNG/PPM)")
    ap.add_argument("--tol", type=int, default=8,
                    help="tolerancia por canal RGB (por defecto 8)")
    ap.add_argument("--max-frac", type=float, default=0.01,
                    help="fraccion maxima de pixeles distintos (0.01)")
    ap.add_argument("--max-mean", type=float, default=None,
                    help="diferencia media maxima por canal (sin limite)")
    ap.add_argument("--fit", choices=("none", "crop", "scale"), default="none",
                    help="ajuste de A al tamano de B (por defecto none)")
    ap.add_argument("--crop-x", type=int, default=0,
                    help="columna de A que pasa a x=0 con --fit crop (0)")
    ap.add_argument("--uniform-frac", type=float, default=0.999,
                    help="fraccion del color dominante que marca frame vacio")
    ap.add_argument("--min-luma", type=float, default=2.0,
                    help="luminancia media minima para considerar contenido")
    ap.add_argument("--out", help="PNG con la diferencia (rojo = distinto)")
    ap.add_argument("--json", action="store_true",
                    help="imprime un objeto JSON al final")
    args = ap.parse_args(argv)

    try:
        a = load_frame(args.a)
        b = load_frame(args.b)
    except (OSError, ValueError) as exc:
        print("error de lectura: %s" % exc, file=sys.stderr)
        return 2

    try:
        aligned, note = fit_to(a, b, args.fit, args.crop_x)
    except (OSError, ValueError) as exc:
        print("error de tamano: %s" % exc, file=sys.stderr)
        return 2

    ia = frame_info(a)
    ib = frame_info(b)
    reason_a = content_reason(ia, args.uniform_frac, args.min_luma)
    reason_b = content_reason(ib, args.uniform_frac, args.min_luma)
    st = compare(aligned, b, args.tol)

    print("A %s %dx%d  dominante=%s %.1f%%  colores=%d  luma=%.2f"
          % (args.a, a.w, a.h, ia["dominant"], ia["dominant_pct"],
             ia["colors"], ia["mean_luma"]))
    print("B %s %dx%d  dominante=%s %.1f%%  colores=%d  luma=%.2f"
          % (args.b, b.w, b.h, ib["dominant"], ib["dominant_pct"],
             ib["colors"], ib["mean_luma"]))
    if aligned.size() != a.size():
        print("ajuste: %s" % note)
    if st["bbox"]:
        x0, y0, x1, y1 = st["bbox"]
        frac_box = ((x1 - x0 + 1) * (y1 - y0 + 1)) / float(st["pixels"])
        print("bbox x=%d..%d y=%d..%d (%.1f%% del area)"
              % (x0, x1, y0, y1, 100.0 * frac_box))
    else:
        print("bbox: sin diferencias")
    print("distintos=%d/%d (%.3f%%)  media=%.3f  max=%d  tol=%d"
          % (st["diff"], st["pixels"], 100.0 * st["frac"],
             st["mean_abs"], st["max_diff"], args.tol))

    content_fail = reason_a or reason_b
    if reason_a:
        print("FRAME SIN CONTENIDO (A): %s" % reason_a, file=sys.stderr)
    if reason_b:
        print("FRAME SIN CONTENIDO (B): %s" % reason_b, file=sys.stderr)

    over_frac = st["frac"] > args.max_frac
    over_mean = args.max_mean is not None and st["mean_abs"] > args.max_mean
    if content_fail:
        print("resultado: FALLA (frame vacio: un frame negro o de un solo "
              "color no cuenta como contenido real)", file=sys.stderr)
        rc = 2
    elif over_frac or over_mean:
        print("resultado: FALLA (%s)"
              % ", ".join(filter(None, [
                  "fraccion %.3f%% > %.3f%%" % (100.0 * st["frac"],
                                               100.0 * args.max_frac)
                  if over_frac else "",
                  "media %.3f > %.3f" % (st["mean_abs"], args.max_mean)
                  if over_mean else ""])), file=sys.stderr)
        rc = 1
    else:
        print("resultado: PASA")
        rc = 0

    if args.out:
        make_diff_image(aligned, b, args.out, args.tol)
        print("diff ->", args.out)

    if args.json:
        print(json.dumps({
            "a": args.a, "b": args.b,
            "size_a": list(a.size()), "size_b": list(b.size()),
            "fit": args.fit, "crop_x": args.crop_x,
            "tol": args.tol, "max_frac": args.max_frac,
            "max_mean": args.max_mean,
            "diff_pixels": st["diff"], "pixels": st["pixels"],
            "frac": st["frac"], "mean_abs": st["mean_abs"],
            "max_diff": st["max_diff"], "bbox": st["bbox"],
            "dominant_a": ia["dominant"], "dominant_b": ib["dominant"],
            "sin_contenido_a": reason_a, "sin_contenido_b": reason_b,
            "pass": rc == 0, "exit": rc,
        }, sort_keys=True))
    return rc


if __name__ == "__main__":
    sys.exit(main())

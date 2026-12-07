#!/usr/bin/env python3
"""Resume una tanda de capturas del oraculo y genera hoja de contactos.

Uso:
  resumen_capturas.py DIR [--tsv FICHERO] [--contacto PNG] [--cols N]

Lee DIR/oraculo_*.png (las deja tools/oraculo_menu.sh), calcula color
dominante, uniformidad, luminancia y bounding box del contenido, escribe
DIR/capturas.tsv y una hoja de contactos para elegir a mano el frame de menu.

No elige el frame automaticamente: imprime un candidato (el ultimo frame con
contenido y sin uniformidad) pero la decision se anota en DIR/eleccion.txt.
"""
import argparse
import glob
import hashlib
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import diff_frames as df  # noqa: E402


def content_bbox(frame, dominant):
    """Bounding box de los pixeles que no son del color dominante."""
    w, h = frame.w, frame.h
    rgb = frame.rgb
    x0, y0, x1, y1 = w, h, -1, -1
    n = 0
    for p in range(w * h):
        i = p * 3
        if (rgb[i], rgb[i + 1], rgb[i + 2]) != dominant:
            n += 1
            x, y = p % w, p // w
            if x < x0: x0 = x
            if y < y0: y0 = y
            if x > x1: x1 = x
            if y > y1: y1 = y
    if not n:
        return None, 0.0
    return (x0, y0, x1, y1), 100.0 * n / (w * h)


def main(argv=None):
    ap = argparse.ArgumentParser(description="Resumen de capturas del oraculo.")
    ap.add_argument("dir")
    ap.add_argument("--tsv", default=None, help="TSV de salida (DIR/capturas.tsv)")
    ap.add_argument("--contacto", default=None,
                    help="PNG de contactos (DIR/contacto.png)")
    ap.add_argument("--cols", type=int, default=3)
    args = ap.parse_args(argv)

    paths = sorted(glob.glob(os.path.join(args.dir, "oraculo_*.png")))
    if not paths:
        print("no hay oraculo_*.png en %s" % args.dir, file=sys.stderr)
        return 1
    tsv_path = args.tsv or os.path.join(args.dir, "capturas.tsv")
    contact_path = args.contacto or os.path.join(args.dir, "contacto.png")

    rows = []
    frames = []
    for path in paths:
        frame = df.load_frame(path)
        info = df.frame_info(frame)
        bbox, non_dom = content_bbox(frame, info["dominant"])
        reason = df.content_reason(info, 0.999, 2.0)
        with open(path, "rb") as fh:
            sha = hashlib.sha256(fh.read()).hexdigest()
        base = os.path.basename(path)
        stem = os.path.splitext(base)[0]
        t = stem[len("oraculo_"):] if stem.startswith("oraculo_") else stem
        rows.append({
            "file": base, "t": t, "w": frame.w, "h": frame.h, "sha256": sha,
            "colors": info["colors"], "dominant": info["dominant"],
            "dominant_pct": info["dominant_pct"],
            "mean_luma": info["mean_luma"], "bbox": bbox,
            "non_dom_pct": non_dom, "reason": reason, "path": path,
        })
        frames.append(frame)

    with open(tsv_path, "w", encoding="utf-8") as fh:
        fh.write("fichero\tt_s\tw\th\tsha256\tcolores\tdominante\t"
                 "dominante_pct\tluma\tbbox_no_dominante\tno_dominante_pct\t"
                 "contenido\n")
        for r in rows:
            bbox = ("%d,%d,%d,%d" % r["bbox"]) if r["bbox"] else "-"
            fh.write("%s\t%s\t%d\t%d\t%s\t%d\t%s\t%.1f\t%.2f\t%s\t%.1f\t%s\n"
                     % (r["file"], r["t"], r["w"], r["h"], r["sha256"],
                        r["colors"], r["dominant"], r["dominant_pct"],
                        r["mean_luma"], bbox, r["non_dom_pct"],
                        "no" if r["reason"] else "si"))
    print("%-24s %6s %5s %6s %8s %8s  %s"
          % ("fichero", "t(s)", "col", "dom%", "luma", "nodom%", "contenido"))
    for r in rows:
        print("%-24s %6s %5d %6.1f %8.2f %8.1f  %s"
              % (r["file"], r["t"], r["colors"], r["dominant_pct"],
                 r["mean_luma"], r["non_dom_pct"],
                 "no (%s)" % r["reason"] if r["reason"] else "si"))
    print("tsv ->", tsv_path)

    # Hoja de contactos: 3 columnas, etiqueta con nombre y contenido.
    try:
        from PIL import Image, ImageDraw
    except ImportError:
        print("sin Pillow: no se genera %s" % contact_path, file=sys.stderr)
        return 0 if any(not r["reason"] for r in rows) else 1
    tw, th, pad, label_h = 240, 136, 8, 18
    cols = max(1, args.cols)
    rows_n = (len(rows) + cols - 1) // cols
    sheet = Image.new("RGB", (cols * (tw + pad) + pad,
                              rows_n * (th + label_h + pad) + pad),
                      (32, 32, 32))
    draw = ImageDraw.Draw(sheet)
    for k, (r, frame) in enumerate(zip(rows, frames)):
        img = Image.frombytes("RGB", (frame.w, frame.h), frame.rgb)
        img.thumbnail((tw, th), Image.Resampling.LANCZOS)
        cx = pad + (k % cols) * (tw + pad)
        cy = pad + (k // cols) * (th + label_h + pad)
        sheet.paste(img, (cx, cy))
        draw.text((cx, cy + th + 2),
                  "%s  dom %.0f%%  nodom %.0f%%"
                  % (os.path.basename(r["file"]), r["dominant_pct"],
                     r["non_dom_pct"]), fill=(230, 230, 230))
    sheet.save(contact_path)
    print("contacto ->", contact_path)

    valid = [r for r in rows if not r["reason"]]
    if valid:
        cand = valid[-1]
        print("candidato (ultimo con contenido): %s" % cand["file"])
        print("revisa la hoja de contactos y anota la eleccion en %s"
              % os.path.join(args.dir, "eleccion.txt"))
        return 0
    print("ninguna captura tiene contenido", file=sys.stderr)
    return 1


if __name__ == "__main__":
    sys.exit(main())

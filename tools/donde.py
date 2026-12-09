#!/usr/bin/env python3
"""Donde cae un PC: EBOOT u overlay, funcion AOT y parte/fichero real.

Uso:  ./donde.py [--corpus DIR] [--overlay-corpus DIR] 0x08AB5ED8 [0x...]

Lee el corpus generado por `psp_recomp --auto`:
  * generated_units.csv (address,span,part,unit_index,file,name): funcion
    concreta por direccion (psp_func_<addr>) y parte que la contiene,
  * auto_codegen_report.json -> part_manifest: tamano y rango de cada parte.

Ya no calcula cubetas de 8 KB/2 KB: esas eran del corpus antiguo y no
corresponden a ninguna funcion. Con `--corpus` (o `PES6_AOT_DIR`) se apunta al
directorio del EBOOT y con `--overlay-corpus` al directorio que contiene
<slug>/ por overlay.
"""
import argparse
import bisect
import csv
import json
import os
import sys

AQUI = os.path.dirname(os.path.abspath(__file__))
RAIZ = os.path.dirname(AQUI)
INDEX = os.path.join(RAIZ, "analysis/ovl/index.json")
FUNC = os.path.join(RAIZ, "analysis/ovl/funciones.csv")
EBOOT = (0x08804000, 0x09C0C000)
CORPUS_EBOOT = [
    os.path.join(RAIZ, "profiles/pes6/generated"),
    os.path.join(RAIZ, "profiles/pes6/generated_auto"),
]
CORPUS_OVL = [
    os.path.join(RAIZ, "profiles/pes6/overlays/generated"),
]


def cargar_funciones():
    por_ventana = {}
    if not os.path.exists(FUNC):
        return por_ventana
    with open(FUNC, encoding="latin1") as f:
        f.readline()
        for linea in f:
            campos = linea.strip().split(",")
            if len(campos) < 3:
                continue
            try:
                nombre = campos[0]
                addr = int(campos[1], 0)
            except ValueError:
                continue
            por_ventana.setdefault(nombre, []).append(addr)
    for v in por_ventana.values():
        v.sort()
    return por_ventana


def _slug(nombre):
    return nombre.replace(".ovl", "").replace("-", "_")


def leer_corpus(directorio):
    """(unidades ordenadas por direccion, partes por nombre)."""
    unidades = []
    ruta = os.path.join(directorio, "generated_units.csv")
    if os.path.exists(ruta):
        with open(ruta, encoding="utf-8") as fh:
            for fila in csv.DictReader(fh):
                try:
                    unidades.append({
                        "address": int(fila["address"], 16),
                        "span": int(fila["span"]),
                        "part": int(fila["part"]),
                        "unit_index": int(fila["unit_index"]),
                        "file": fila["file"],
                        "name": fila["name"],
                    })
                except (KeyError, ValueError):
                    continue
        unidades.sort(key=lambda u: u["address"])
    partes = {}
    informe = os.path.join(directorio, "auto_codegen_report.json")
    if os.path.exists(informe):
        try:
            datos = json.load(open(informe, encoding="utf-8"))
            for parte in datos.get("part_manifest", []):
                partes[parte["file"]] = {
                    "units": parte.get("units", 0),
                    "bytes": parte.get("bytes", 0),
                    "file_bytes": parte.get("file_bytes", parte.get("bytes", 0)),
                    "first": int(parte.get("first", "0x0"), 16),
                    "last": int(parte.get("last", "0x0"), 16),
                }
        except (OSError, ValueError, KeyError):
            partes = {}
    return unidades, partes


def buscar_unidad(unidades, pc):
    if not unidades:
        return None
    direcciones = [u["address"] for u in unidades]
    i = bisect.bisect_right(direcciones, pc) - 1
    if i < 0:
        return None
    unidad = unidades[i]
    dentro = unidad["address"] <= pc < unidad["address"] + unidad["span"]
    unidad["dentro"] = dentro
    return unidad


def buscar_parte(partes, pc):
    for nombre, parte in partes.items():
        if parte["first"] <= pc < parte["last"]:
            return nombre, parte
    return None, None


def _directorio_overlay(slug, arg_corpus, arg_ovl):
    candidatos = []
    if arg_corpus:
        # --corpus es el EBOOT; solo sirve aqui si contiene <slug>/.
        candidatos.append(os.path.join(arg_corpus, slug))
    if arg_ovl:
        candidatos.append(os.path.join(arg_ovl, slug))
    candidatos += [os.path.join(d, slug) for d in CORPUS_OVL]
    for ruta in candidatos:
        if os.path.exists(os.path.join(ruta, "generated_units.csv")):
            return ruta
    return None


def _directorio_eboot(arg_corpus):
    candidatos = []
    if arg_corpus:
        candidatos.append(arg_corpus)
    if os.environ.get("PES6_AOT_DIR"):
        candidatos.append(os.environ["PES6_AOT_DIR"])
    candidatos += CORPUS_EBOOT
    for ruta in candidatos:
        if ruta and os.path.exists(os.path.join(ruta, "generated_units.csv")):
            return ruta
    return None


def main():
    ap = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--corpus", default=None,
                    help="directorio del corpus AOT del EBOOT")
    ap.add_argument("--overlay-corpus", default=None,
                    help="directorio que contiene <slug>/ de cada overlay")
    ap.add_argument("pcs", nargs="+", help="direcciones (0x...)")
    a = ap.parse_args()

    datos = json.load(open(INDEX, encoding="utf-8"))
    overlays = [o for o in datos["overlays"] if o.get("present")]
    funciones = cargar_funciones()
    for texto in a.pcs:
        pc = int(texto, 0)
        print("PC 0x%08X" % pc)
        corpus = None
        en_ovl = False
        for o in overlays:
            fin = o["load"] + o["text_size"] + o["data_size"] + o.get("bss_size", 0) + 0x40
            if o["load"] <= pc < fin:
                en_ovl = True
                off = pc - o["load"]
                print("  overlay %-18s ventana 0x%08X-0x%08X  offset +0x%X"
                      % (o["name"], o["load"], fin, off))
                lista = funciones.get(o["name"], [])
                previa = [x for x in lista if x <= pc]
                if previa:
                    print("  funcion conocida mas cercana: 0x%08X (+0x%X)"
                          % (previa[-1], pc - previa[-1]))
                corpus = _directorio_overlay(_slug(o["name"]), a.corpus,
                                             a.overlay_corpus)
                break
        if not en_ovl:
            if EBOOT[0] <= pc < EBOOT[1]:
                print("  EBOOT (imagen) offset +0x%X" % (pc - EBOOT[0]))
                lista = funciones.get(datos.get("juego", "ULES00476"), [])
                previa = [x for x in lista if x <= pc]
                if previa:
                    print("  funcion conocida mas cercana: 0x%08X (+0x%X)"
                          % (previa[-1], pc - previa[-1]))
                corpus = _directorio_eboot(a.corpus)
            else:
                print("  fuera de EBOOT y de las ventanas de overlay")
                continue

        if corpus is None:
            print("  sin corpus AOT localizado (usa --corpus/--overlay-corpus)")
            continue
        unidades, partes = leer_corpus(corpus)
        print("  corpus: %s" % os.path.relpath(corpus, RAIZ))
        unidad = buscar_unidad(unidades, pc)
        if unidad is not None:
            estado = "dentro" if unidad["dentro"] else "mas cercana por debajo"
            print("  funcion AOT: %s (%s, span %d B, unidad %d)"
                  % (unidad["name"], estado, unidad["span"], unidad["unit_index"]))
            parte = unidad["file"]
            info = partes.get(parte)
        else:
            parte, info = buscar_parte(partes, pc)
        if parte:
            if info:
                print("  parte: %s (%d unidades, %.2f MB de fichero, 0x%08X-0x%08X)"
                      % (parte, info["units"],
                         info.get("file_bytes", info["bytes"]) / (1024.0 * 1024.0),
                         info["first"], info["last"]))
            else:
                print("  parte: %s" % parte)
        else:
            print("  sin parte en part_manifest")


if __name__ == "__main__":
    if len(sys.argv) < 2 or sys.argv[1] in ("-h", "--help"):
        sys.exit(__doc__)
    main()

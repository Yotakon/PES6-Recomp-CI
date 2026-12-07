#!/usr/bin/env python3
"""Anade a pes6_semillas_auto.csv los destinos del .text principal que el codigo
de los overlays llama (ctx.pc = 0x08XXXXXX) y que el corpus principal no registra.

Sin esas semillas, la llamada overlay -> principal cae en un "miss" que el host
omite (v0 queda intacto) y el juego sigue con estado corrupto.

Uso: tools/semillas_desde_overlays.py   (desde la raiz; requiere corpus y overlays generados)
"""
import glob
import re

TEXT_LO, TEXT_HI = 0x08804000, 0x08998A0C
SEMILLAS = "profiles/pes6/analysis/pes6_semillas_auto.csv"


def main():
    reg = set()
    for f in glob.glob("profiles/pes6/generated/generated_unit_*.cpp") + [
            "profiles/pes6/generated/generated_registry.cpp"]:
        s = open(f).read()
        for m in re.finditer(r"register_(?:function|block)\w*\(0x([0-9A-Fa-f]{8})u", s):
            reg.add(int(m.group(1), 16))
        for m in re.finditer(r"^L_([0-9A-F]{8}):", s, re.M):
            reg.add(int(m.group(1), 16))
    tg = set()
    for f in glob.glob("profiles/pes6/overlays/generated/*/generated_unit_*.cpp"):
        for m in re.finditer(r"ctx\.pc = 0x(08[0-9A-F]{6})u;", open(f).read()):
            a = int(m.group(1), 16)
            if TEXT_LO <= a < TEXT_HI and a % 4 == 0:
                tg.add(a)
    nuevos = sorted(a for a in tg if a not in reg)
    actuales = [l for l in open(SEMILLAS).read().split() if l.startswith("0x")]
    todas = sorted(set(actuales) | {"0x%08X" % a for a in nuevos})
    open(SEMILLAS, "w").write("\n".join(todas) + "\n")
    print("destinos overlay->principal: %d, sin registrar: %d, semillas: %d -> %d"
          % (len(tg), len(nuevos), len(actuales), len(todas)))


if __name__ == "__main__":
    main()

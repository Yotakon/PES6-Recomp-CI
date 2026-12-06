#!/usr/bin/env python3
"""Lista y extrae ficheros de una ISO 9660 de PSP sin dependencias externas.

Uso:
  extraer_iso.py ISO --listar USRDIR           # lista PSP_GAME/USRDIR
  extraer_iso.py ISO --extraer USRDIR/0_sound.afs -o assets/0_sound.afs
  extraer_iso.py ISO --extraer-todo USRDIR -o assets   # extrae la carpeta

Pensado para preparar `assets/` del port de PES 6 PSP (0_sound.afs, e_text.afs,
over.afs, pes6.pmf...). Solo ISO 9660 plano (sector 2048); no soporta UDF.
"""
import argparse
import os
import struct
import sys

SECTOR = 2048


class Iso:
    def __init__(self, path):
        self.f = open(path, "rb")
        pvd = self.sector(16)
        if pvd[1:6] != b"CD001":
            raise SystemExit("no es una ISO 9660 (falta CD001 en el sector 16)")
        root = pvd[156:190]
        self.root_ext = struct.unpack_from("<I", root, 2)[0]
        self.root_size = struct.unpack_from("<I", root, 10)[0]

    def sector(self, n):
        self.f.seek(n * SECTOR)
        return self.f.read(SECTOR)

    def entries(self, extent, size):
        self.f.seek(extent * SECTOR)
        data = self.f.read(size)
        off = 0
        while off < len(data):
            length = data[off]
            if length == 0:
                off = (off // SECTOR + 1) * SECTOR
                continue
            rec = data[off:off + length]
            name_len = rec[32]
            name = rec[33:33 + name_len].split(b";")[0].decode("latin1")
            ext = struct.unpack_from("<I", rec, 2)[0]
            size2 = struct.unpack_from("<I", rec, 10)[0]
            flags = rec[25]
            if name not in (".", ".."):
                yield name, ext, size2, flags
            off += length

    def walk(self, parts):
        ext, size = self.root_ext, self.root_size
        for part in parts:
            for name, e, s, flags in self.entries(ext, size):
                if name.upper() == part.upper():
                    ext, size = e, s
                    break
            else:
                raise SystemExit("no encontrado: " + part)
        return ext, size

    def extract(self, parts, out):
        ext, size = self.walk(parts)
        os.makedirs(os.path.dirname(out) or ".", exist_ok=True)
        with open(out, "wb") as g:
            self.f.seek(ext * SECTOR)
            rest = size
            while rest > 0:
                chunk = self.f.read(min(1 << 20, rest))
                if not chunk:
                    break
                g.write(chunk)
                rest -= len(chunk)
        return size


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("iso")
    ap.add_argument("--listar", metavar="RUTA", help="carpeta a listar, p.ej. PSP_GAME/USRDIR")
    ap.add_argument("--extraer", metavar="RUTA", help="fichero a extraer")
    ap.add_argument("--extraer-todo", metavar="RUTA", help="carpeta a extraer completa")
    ap.add_argument("-o", "--salida", required=False, help="fichero o carpeta de destino")
    a = ap.parse_args()

    iso = Iso(a.iso)
    if a.listar:
        ext, size = iso.walk(a.listar.split("/"))
        for name, e, s, flags in iso.entries(ext, size):
            print(f"{'dir ' if flags & 2 else '    '}{s:>12} {name}")
        return 0
    if a.extraer:
        out = a.salida or os.path.basename(a.extraer)
        n = iso.extract(a.extraer.split("/"), out)
        print(f"{out}: {n} B")
        return 0
    if a.extraer_todo:
        base = a.salida or os.path.basename(a.extraer_todo.rstrip("/"))
        ext, size = iso.walk(a.extraer_todo.split("/"))

        def rec(e, s, dest):
            for name, e2, s2, flags in iso.entries(e, s):
                if flags & 2:
                    continue
                iso.extract(a.extraer_todo.split("/") + [name], os.path.join(dest, name))
        rec(ext, size, base)
        return 0
    ap.print_help()
    return 2


if __name__ == "__main__":
    sys.exit(main())

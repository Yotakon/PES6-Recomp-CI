#!/usr/bin/env python3
"""Extrae el mapa NID -> nombre de los stubs de pspsdk.

Los `.a` de pspsdk guardan, por cada import, un objeto con `.rodata.sceNid`
(el NID) y el símbolo de la función. Sirve para poner nombre a los NID del
juego que no están en `configs/nids.csv` (por ejemplo sceMpeg, sceUtility o
ModuleMgrForUser).

Uso:
  tools/nids_pspsdk.py ~/kbuild/pspdev/psp/sdk/lib/libpspmpeg.a -o nids.csv
  tools/nids_pspsdk.py LIBDIR/*.a --out nids.csv
  tools/nids_pspsdk.py --filter profiles/pes6/analysis/pes6_imports.csv \
      --out profiles/pes6/analysis/pes6_nids_resueltos.csv

Salida: `nid,name,library,object`.
"""
import argparse
import csv
import glob
import os
import struct
import sys


def ar_members(path):
    data = open(path, "rb").read()
    if not data.startswith(b"!<arch>\n"):
        raise SystemExit(f"{path}: no es un archivo ar")
    pos = 8
    long_names = b""
    while pos + 60 <= len(data):
        header = data[pos:pos + 60]
        name = header[:16].decode("latin1").strip()
        size_field = header[48:58].decode("latin1").strip()
        try:
            size = int(size_field)
        except ValueError:
            break
        body = data[pos + 60:pos + 60 + size]
        pos += 60 + size + (size & 1)
        if name in ("/", "//"):
            if name == "//":
                long_names = body
            continue
        if name.startswith("/") and name[1:].isdigit():
            off = int(name[1:])
            end = long_names.find(b"/\n", off)
            name = long_names[off:end].decode("latin1")
        yield name, body


def elf_sections(body):
    if len(body) < 52 or body[:4] != b"\x7fELF" or body[4] != 1 or body[5] != 1:
        return None
    e_shoff = struct.unpack_from("<I", body, 32)[0]
    e_shentsize = struct.unpack_from("<H", body, 46)[0]
    e_shnum = struct.unpack_from("<H", body, 48)[0]
    e_shstrndx = struct.unpack_from("<H", body, 50)[0]
    if e_shentsize < 40 or e_shoff + e_shentsize * e_shnum > len(body):
        return None
    sections = []
    for i in range(e_shnum):
        fields = struct.unpack_from("<IIIIIIIIII", body, e_shoff + i * e_shentsize)
        sections.append({
            "name_off": fields[0], "type": fields[1], "flags": fields[2],
            "addr": fields[3], "off": fields[4], "size": fields[5],
            "link": fields[6], "info": fields[7], "entsize": fields[9],
        })
    if e_shstrndx >= len(sections):
        return None
    str_sec = sections[e_shstrndx]
    names = body[str_sec["off"]:str_sec["off"] + str_sec["size"]]
    for section in sections:
        end = names.find(b"\0", section["name_off"])
        section["name"] = names[section["name_off"]:end].decode("latin1")
    return sections


def object_nids(body):
    sections = elf_sections(body)
    if not sections:
        return []
    nid_sec = next((s for s in sections if s["name"] == ".rodata.sceNid"), None)
    sym_sec = next((s for s in sections if s["type"] == 2), None)
    if nid_sec is None or sym_sec is None:
        return []
    str_sec = sections[sym_sec["link"]] if sym_sec["link"] < len(sections) else None
    if str_sec is None:
        return []
    strings = body[str_sec["off"]:str_sec["off"] + str_sec["size"]]
    nids = [struct.unpack_from("<I", body, nid_sec["off"] + i)[0]
            for i in range(0, nid_sec["size"] - 3, 4)]
    functions = []
    entsize = sym_sec["entsize"] or 16
    for i in range(0, sym_sec["size"] - entsize + 1, entsize):
        fields = struct.unpack_from("<IIIBBH", body, sym_sec["off"] + i)
        name_off, _, _, info, _, shndx = fields
        if (info & 0xF) != 2 or shndx == 0:  # STT_FUNC definido
            continue
        end = strings.find(b"\0", name_off)
        name = strings[name_off:end].decode("latin1")
        if name and not name.startswith("$"):
            functions.append(name)
    if not functions:
        return []
    name = functions[0]
    return [(nid, name) for nid in nids]


def main():
    parser = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    parser.add_argument("archivos", nargs="+", help="ficheros .a o globs")
    parser.add_argument("--filter", help="CSV con columnas nid,library (opcional)")
    parser.add_argument("--out", help="CSV de salida (por defecto stdout)")
    args = parser.parse_args()

    patterns = []
    for pattern in args.archivos:
        matches = sorted(glob.glob(pattern))
        patterns.extend(matches or [pattern])

    mapping = {}
    for path in patterns:
        library = os.path.basename(path)
        if library.startswith("lib"):
            library = library[3:]
        if library.endswith(".a"):
            library = library[:-2]
        try:
            for member, body in ar_members(path):
                for nid, name in object_nids(body):
                    mapping.setdefault(nid, (name, library, member))
        except (OSError, ValueError) as exc:
            print(f"{path}: {exc}", file=sys.stderr)

    wanted = None
    if args.filter:
        wanted = set()
        with open(args.filter, newline="") as fh:
            for row in csv.DictReader(fh):
                wanted.add(int(row["nid"], 0))

    rows = []
    for nid, (name, library, member) in sorted(mapping.items()):
        if wanted is not None and nid not in wanted:
            continue
        rows.append({"nid": f"0x{nid:08X}", "name": name,
                     "library": library, "object": member})

    out = open(args.out, "w", newline="") if args.out else sys.stdout
    writer = csv.DictWriter(out, fieldnames=["nid", "name", "library", "object"])
    writer.writeheader()
    writer.writerows(rows)
    if args.out:
        out.close()
        print(f"{args.out}: {len(rows)} NID")
    return 0


if __name__ == "__main__":
    sys.exit(main())

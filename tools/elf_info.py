#!/usr/bin/env python3
"""Inspector de un EBOOT.BIN/ELF de PSP ya descifrado (PES 6 PSP, base 0x08804000).

Muestra secciones, overlays con su direccion de carga, modulos importados con sus
NID y una estimacion de funciones por prologo `addiu sp, sp, -N`.

Uso:
  ./elf_info.py EBOOT.ELF                 resumen
  ./elf_info.py EBOOT.ELF --imports       solo imports (modulo: NID...)
  ./elf_info.py EBOOT.ELF --overlays      solo overlays y direcciones
  ./elf_info.py EBOOT.ELF --json          resumen en JSON

El ELF se obtiene con tools/descifrar_eboot.sh a partir del EBOOT.BIN original.
"""
import argparse
import json
import struct
import sys

PT_LOAD, SHT_SYMTAB, SHT_NOBITS, SHT_PROGBITS = 1, 2, 8, 1


class Elf:
    def __init__(self, path):
        self.path = path
        self.d = data = open(path, "rb").read()
        if data[:4] != b"\x7fELF":
            raise SystemExit("no es un ELF (descifra primero el EBOOT.BIN)")
        if data[4] != 1 or data[5] != 1:
            raise SystemExit("se esperaba ELF32 little-endian")
        (self.e_type, self.e_machine, _, self.entry, phoff, shoff, self.flags,
         _, _, phnum, _, shnum, shstrndx) = struct.unpack_from(
            "<HHIIIIIHHHHHH", data, 16)
        self.ph = [struct.unpack_from("<IIIIIIII", data, phoff + i * 32)
                   for i in range(phnum)]
        self.sh = [struct.unpack_from("<IIIIIIIIII", data, shoff + i * 40)
                   for i in range(shnum)]
        strsh = self.sh[shstrndx]
        self.shstr = data[strsh[4]:strsh[4] + strsh[5]]

    def sec_name(self, off):
        end = self.shstr.find(b"\0", off)
        return self.shstr[off:end].decode("latin1")

    def sections(self):
        out = []
        for i, s in enumerate(self.sh):
            name = self.sec_name(s[0])
            out.append({"idx": i, "name": name, "type": s[1], "flags": s[2],
                        "addr": s[3], "off": s[4], "size": s[5],
                        "entsize": s[9]})
        return out

    def section(self, name):
        for s in self.sections():
            if s["name"] == name:
                return s
        return None

    def read_sec(self, name):
        s = self.section(name)
        if not s:
            return b""
        return self.d[s["off"]:s["off"] + s["size"]]

    def cstr(self, addr):
        s = self.section(".rodata.sceResident") or self.section(".data")
        if not s or not (s["addr"] <= addr < s["addr"] + s["size"]):
            return f"<{addr:08x}>"
        base = s["off"] + (addr - s["addr"])
        end = self.d.find(b"\0", base)
        return self.d[base:end].decode("latin1", "replace")

    def imports(self):
        """Modulos de .lib.stub: entrada de 20 bytes."""
        stub = self.read_sec(".lib.stub")
        mods = []
        for off in range(0, len(stub) - 19, 20):
            name_p, ver, attr = struct.unpack_from("<IHH", stub, off)
            count = struct.unpack_from("<H", stub, off + 10)[0]
            nid_p, vstub_p = struct.unpack_from("<II", stub, off + 12)
            if not (0x08800000 <= name_p < 0x0A000000):
                continue
            count = max(0, min(count, 64))
            nids = []
            if 0x08800000 <= nid_p < 0x0A000000:
                for k in range(count):
                    pos = self._file_off(nid_p + 4 * k)
                    if pos is not None:
                        nids.append(struct.unpack_from("<I", self.d, pos)[0])
            mods.append({"name": self.cstr(name_p), "version": ver,
                         "attribute": attr, "vstub_count": count,
                         "nids": nids})
        return mods

    def _file_off(self, addr):
        for p in self.ph:
            p_type, p_off, p_va, p_pa, p_fsz = p[0], p[1], p[2], p[3], p[4]
            if p_type == PT_LOAD and p_va <= addr < p_va + p_fsz:
                return p_off + (addr - p_va)
        return None

    def overlays(self):
        return [s for s in self.sections()
                if not s["name"].startswith(".rel")
                and s["addr"] and (s["name"].endswith(".ovl")
                                   or s["name"].endswith("_dummy"))]

    def estimate_functions(self):
        """Cuenta prologos addiu sp,sp,-imm alineados a 4 en .text."""
        t = self.section(".text")
        if not t:
            return 0, 0
        base, off, size = t["addr"], t["off"], t["size"]
        hits = 0
        for a in range(0, size - 4, 4):
            ins = struct.unpack_from("<I", self.d, off + a)[0]
            if (ins & 0xFFFF0000) == 0x27BD0000:  # addiu $sp,$sp,imm
                imm = struct.unpack("<h", struct.pack("<H", ins & 0xFFFF))[0]
                if imm < 0:
                    hits += 1
        return hits, size


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("elf")
    g = ap.add_mutually_exclusive_group()
    g.add_argument("--imports", action="store_true")
    g.add_argument("--overlays", action="store_true")
    g.add_argument("--json", action="store_true")
    a = ap.parse_args()

    e = Elf(a.elf)
    funcs, tsize = e.estimate_functions()
    mods = e.imports()
    ovls = e.overlays()
    data = {
        "elf": a.elf,
        "entry": e.entry,
        "text": {"addr": e.section(".text")["addr"], "size": tsize},
        "data": {"addr": e.section(".data")["addr"],
                 "size": e.section(".data")["size"]},
        "bss_addr": e.section(".bss")["addr"] if e.section(".bss") else None,
        "function_prologues": funcs,
        "imports": mods,
        "overlays": [{"name": o["name"], "addr": o["addr"]} for o in ovls],
    }

    if a.json:
        print(json.dumps(data, indent=1))
        return

    if a.imports:
        for m in mods:
            print(f"{m['name']} (v{m['version']:04x}, {m['vstub_count']}): "
                  + " ".join(f"{n:08X}" for n in m["nids"]))
        print(f"-- {len(mods)} modulos, "
              f"{sum(len(m['nids']) for m in mods)} NID")
        return

    if a.overlays:
        for o in ovls:
            print(f"{o['addr']:08X} {o['name']}")
        print(f"-- {len(ovls)} overlays")
        return

    print(f"ELF      {a.elf}")
    print(f"entry    0x{e.entry:08X}")
    print(f".text    0x{data['text']['addr']:08X} {tsize} B")
    print(f".data    0x{data['data']['addr']:08X} {data['data']['size']} B")
    print(f"prologos {funcs} (estimacion de funciones)")
    print(f"imports  {len(mods)} modulos / {sum(len(m['nids']) for m in mods)} NID")
    print(f"overlays {len(ovls)}")
    for o in ovls:
        print(f"  0x{o['addr']:08X} {o['name']}")


if __name__ == "__main__":
    sys.exit(main())

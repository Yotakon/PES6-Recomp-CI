#!/usr/bin/env python3
"""Analiza los prólogos de `.text` que no cubre el corpus AOT.

El analizador de PSPRecomp siembra funciones desde `jal`, punteros
materializados y la entry; no resuelve tablas de salto ni punteros guardados en
`.data`. Este script recupera los candidatos que quedan en los huecos:

1. Prólogos `addiu sp, sp, -N` fuera de las funciones ya conocidas.
2. Tablas de salto: `lui` + `sll/addu` + `lw` + `jr`, con entradas absolutas o
   relativas.
3. Punteros absolutos a `.text` en secciones no ejecutables (`.data`).
4. Direcciones formadas con `lui` + `ori/addiu` en el propio código.

Para cada candidato escribe una fila compatible con el CSV de `psp_analyze`
(`name,address,instructions,...`) y una columna `evidence` con el origen. El CSV
completo sirve para auditar; el CSV verificado solo incluye candidatos con una
referencia estática y sin instrucciones no soportadas.

Uso:
  tools/tablas_salto.py assets/pes6_EBOOT.ELF \
      --known profiles/pes6/analysis/pes6_functions_aot.csv \
      --out profiles/pes6/analysis/pes6_prologos_hueco.csv \
      --verified profiles/pes6/analysis/pes6_prologos_verificados.csv \
      --json build/pes6/analysis/tablas_salto.json

  tools/tablas_salto.py ELF --known CSV --out CSV --solo-prologos
  tools/tablas_salto.py ELF --known CSV --out CSV --check

Requiere capstone (`pip install capstone`), igual que `tools/funciones.py`.
"""
import argparse
import collections
import csv
import json
import os
import struct
import sys

try:
    from capstone import Cs, CS_ARCH_MIPS, CS_MODE_MIPS32, CS_MODE_LITTLE_ENDIAN
except ImportError:
    sys.exit("falta capstone: pip install capstone")

from elf_info import Elf

DEFAULT_LO = 0x08804000
DEFAULT_HI = 0x08998A0C
MAX_INSTRUCTIONS = 4096
TERMINATORS = {"jr", "j"}
CONDITIONAL = {
    "beq", "beqz", "bne", "bnez", "beql", "bnel", "beqzl", "bnezl",
    "bgez", "bgezal", "bgezall", "bgtz", "bgtzl", "blez", "blezl",
    "bltz", "bltzal", "bltzall", "bgezl", "bltzl",
}
CALLS = {"jal", "bal"}
INDIRECT = {"jalr"}


class Image:
    def __init__(self, elf):
        self.elf = elf
        self.data = elf.d
        self.md = Cs(CS_ARCH_MIPS, CS_MODE_MIPS32 + CS_MODE_LITTLE_ENDIAN)
        self.md.detail = True
        self._cache = {}

    def file_offset(self, address):
        return self.elf._file_off(address)

    def word(self, address):
        off = self.file_offset(address)
        if off is None or off < 0 or off + 4 > len(self.data):
            return 0
        return struct.unpack_from("<I", self.data, off)[0]

    def decode(self, address):
        if address in self._cache:
            return self._cache[address]
        word = self.word(address)
        instructions = list(self.md.disasm(struct.pack("<I", word), address))
        result = instructions[0] if instructions else None
        self._cache[address] = result
        return result

    def is_code(self, address, lo, hi):
        return lo <= address < hi and (address & 3) == 0


def load_known(paths):
    """Devuelve (starts, intervalos) de las funciones ya analizadas."""
    starts = set()
    intervals = []
    for path in paths:
        with open(path, newline="") as fh:
            reader = csv.DictReader(fh)
            if not reader.fieldnames:
                continue
            for row in reader:
                try:
                    address = int(row["address"], 0)
                except (KeyError, ValueError):
                    continue
                if "instructions" in row and row["instructions"]:
                    count = int(row["instructions"], 0)
                    size = count * 4
                elif "size" in row and row["size"]:
                    size = int(row["size"], 0)
                else:
                    continue
                starts.add(address)
                if size > 0:
                    intervals.append((address, address + size))
    intervals.sort()
    merged = []
    for start, end in intervals:
        if merged and start <= merged[-1][1]:
            merged[-1] = (merged[-1][0], max(merged[-1][1], end))
        else:
            merged.append((start, end))
    return starts, merged


def gaps(lo, hi, intervals):
    out = []
    cursor = lo
    for start, end in intervals:
        if start > cursor:
            out.append((cursor, start))
        cursor = max(cursor, end)
    if cursor < hi:
        out.append((cursor, hi))
    return out


def is_prologue(word):
    return (word & 0xFFFF0000) == 0x27BD0000 and (word & 0x8000) != 0


def find_prologues(image, lo, hi, intervals):
    found = []
    for start, end in gaps(lo, hi, intervals):
        for address in range((start + 3) & ~3, end, 4):
            if is_prologue(image.word(address)):
                found.append(address)
    return sorted(set(found))


def const_of(image, window, reg, index, depth=0):
    """Resuelve `lui` + (`addiu`|`ori`) de un registro dentro de la ventana.

    Encadena registros: `v0 = a3 - 0x281c` con `a3 = lui 0x089b` da
    0x089AD7E4. Sin esto no se detectan las tablas cuyo puntero se construye en
    dos pasos, que es el caso de sub_08984DC0 (tabla 0x089AD7E4).
    """
    if depth > 4:
        return None
    high = None
    low = None
    for k in range(index - 1, max(-1, index - 20), -1):
        insn = window[k]
        parts = insn.op_str.split(",")
        if len(parts) < 2 or parts[0].strip() != reg:
            continue
        if insn.mnemonic == "lui":
            high = int(parts[1].strip(), 0)
        elif insn.mnemonic in ("addiu", "ori") and len(parts) >= 3:
            value = int(parts[2].strip(), 0)
            base = const_of(image, window, parts[1].strip(), k, depth + 1)
            if base is not None:
                if insn.mnemonic == "ori":
                    return (base | (value & 0xFFFF)) & 0xFFFFFFFF
                return (base + value) & 0xFFFFFFFF
            low = value
        if high is not None and low is not None:
            if insn.mnemonic == "ori":
                return (high << 16) | (low & 0xFFFF)
            return (high << 16) + low
    if high is not None and low is None:
        return high << 16  # `lui` sin `addiu`: base tal cual
    return None


def scan_jump_tables(image, lo, hi, wanted):
    """Devuelve (tablas, destinos) de patrones `jr` con tabla.

    Solo se aceptan entradas absolutas a `.text` (>= 2) o entradas relativas que
    caigan exactamente en un prólogo candidato; así no se confunden tablas de
    datos ni saltos internos con funciones nuevas.
    """
    window = collections.deque(maxlen=48)
    tables = []
    targets = {}
    for address in range(lo, hi, 4):
        insn = image.decode(address)
        if insn is None:
            continue
        window.append(insn)
        if insn.mnemonic != "jr":
            continue
        jump_reg = insn.op_str.strip()
        if jump_reg == "$ra":
            continue
        load = None
        load_index = None
        for k in range(len(window) - 2, -1, -1):
            candidate = window[k]
            parts = candidate.op_str.split(",")
            if (candidate.mnemonic == "lw" and len(parts) >= 2
                    and parts[0].strip() == jump_reg):
                load = candidate
                load_index = k
                break
        if load is None:
            continue
        memory = load.op_str.split(",", 1)[1].strip()
        if "(" not in memory or ")" not in memory:
            continue
        base = memory[memory.find("(") + 1:memory.find(")")].strip()
        table = None
        for k in range(load_index - 1, max(-1, load_index - 16), -1):
            insn2 = window[k]
            parts = insn2.op_str.split(",")
            if insn2.mnemonic == "addu" and len(parts) == 3 and parts[0].strip() == base:
                left = const_of(image, window, parts[1].strip(), k)
                right = const_of(image, window, parts[2].strip(), k)
                table = left if left is not None else right
                if table is not None:
                    break
        if table is None:
            table = const_of(image, window, base, load_index)
        if table is None:
            continue
        if not (lo <= table < hi or 0x08900000 <= table < 0x08A00000):
            continue
        absolute = set()
        relative = set()
        for i in range(64):
            value = image.word(table + 4 * i)
            if image.is_code(value, lo, hi):
                absolute.add(value)
            else:
                for candidate in (table + value, table + 4 * i + value,
                                  0x08804000 + value, 0x08900000 + value,
                                  0x08920000 + value):
                    if candidate in wanted:
                        relative.add(candidate)
                        break
        found = absolute | relative
        if len(absolute) >= 2 or relative:
            tables.append({"jr": address, "table": table,
                           "absolute": len(absolute), "relative": len(relative)})
            for target in found:
                targets.setdefault(target, []).append(table)
    return tables, targets


def table_coverage(image, tables, intervals, lo, hi):
    """Destinos de tabla que caen DENTRO de una funcion ya conocida.

    El generador emite cada funcion como un bloque de C++ con sus etiquetas
    internas, pero un `jr` por tabla sale del flujo y el runtime no encuentra
    nada en ese PC: el destino no es una funcion nueva, es un bloque que falta
    en la funcion que lo contiene. Esta lista es el trabajo pendiente del
    codegen (caso real: 0x08984DEC dentro de sub_08984DC0).
    """
    rows = []
    for table in tables:
        base = table["table"]
        for i in range(64):
            value = image.word(base + 4 * i)
            if not image.is_code(value, lo, hi):
                continue
            owner = None
            for start, end in intervals:
                if start <= value < end:
                    owner = start
                    break
            if owner is None or owner == value:
                continue
            rows.append({"jr": f"0x{table['jr']:08X}",
                         "table": f"0x{base:08X}",
                         "index": i,
                         "target": f"0x{value:08X}",
                         "owner": f"0x{owner:08X}"})
    return rows


def scan_data_pointers(image, elf, lo, hi, wanted):
    """Punteros absolutos a `.text` en secciones no ejecutables."""
    targets = {}
    for section in elf.sections():
        if section["type"] != 1 or section["flags"] & 0x4:
            continue
        raw = elf.d[section["off"]:section["off"] + section["size"]]
        for offset in range(0, len(raw) - 3, 4):
            value = struct.unpack_from("<I", raw, offset)[0]
            if value in wanted:
                targets.setdefault(value, []).append(
                    section["name"] + "@" + hex(section["addr"] + offset))
    return targets


def scan_immediates(image, lo, hi, wanted):
    """Direcciones construidas con lui + addiu/ori."""
    found = {}
    window = collections.deque(maxlen=24)
    for address in range(lo, hi, 4):
        insn = image.decode(address)
        if insn is None:
            continue
        window.append(insn)
        if insn.mnemonic not in ("addiu", "ori"):
            continue
        parts = insn.op_str.split(",")
        if len(parts) < 3:
            continue
        reg = parts[0].strip()
        if parts[1].strip() != reg:
            continue
        value = const_of(image, window, reg, len(window) - 1)
        if value in wanted:
            found.setdefault(value, []).append(address)
    return found


def analyze(image, address, limit, lo, hi):
    count = 0
    blocks = 1
    direct = 0
    indirect = 0
    unsupported = 0
    terminator = None
    pc = address
    while pc < limit and count < MAX_INSTRUCTIONS:
        insn = image.decode(pc)
        if insn is None:
            unsupported += 1
            pc += 4
            count += 1
            continue
        count += 1
        if insn.mnemonic in CONDITIONAL:
            blocks += 1
        elif insn.mnemonic in TERMINATORS:
            blocks += 1
        if insn.mnemonic in CALLS:
            direct += 1
        elif insn.mnemonic in INDIRECT:
            indirect += 1
        elif insn.mnemonic == "syscall":
            unsupported += 1
        if insn.mnemonic in TERMINATORS:
            # El delay slot forma parte de la funcion.
            if pc + 4 < limit and image.decode(pc + 4) is not None:
                count += 1
            terminator = insn.mnemonic
            pc += 8
            break
        pc += 4
    return {
        "instructions": count,
        "basic_blocks": blocks,
        "direct_calls": direct,
        "indirect_call_sites": indirect,
        "unsupported": unsupported,
        "truncated": terminator is None,
    }


def next_boundary(address, boundaries, gap_end, maximum):
    for value in boundaries:
        if value > address:
            return min(value, gap_end, address + maximum)
    return min(gap_end, address + maximum)


def main():
    parser = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    parser.add_argument("elf", help="ELF descifrado del juego")
    parser.add_argument("--known", action="append", default=[],
                        help="CSV de funciones ya conocidas (repetible)")
    parser.add_argument("--out", help="CSV con todos los prólogos de hueco")
    parser.add_argument("--verified", help="CSV solo con candidatos referenciados")
    parser.add_argument("--merge", help="CSV con --known + verificados (para AOT)")
    parser.add_argument("--json", help="informe JSON")
    parser.add_argument("--lo", default=hex(DEFAULT_LO), help="inicio de .text")
    parser.add_argument("--hi", default=hex(DEFAULT_HI), help="fin de .text")
    parser.add_argument("--solo-prologos", action="store_true",
                        help="no busca tablas ni punteros; solo prólogos")
    parser.add_argument("--tablas-csv",
                        help="CSV de destinos de tabla dentro de funciones ya conocidas")
    parser.add_argument("--check", action="store_true",
                        help="no escribe CSV; solo resume")
    parser.add_argument("--volcar-tabla", action="append", default=[],
                        help="vuelca las entradas de una tabla de salto (base, hex; repetible)")
    parser.add_argument("--max-size", type=int, default=0x2000,
                        help="tamano maximo de una funcion candidata en bytes")
    args = parser.parse_args()

    lo = int(args.lo, 0)
    hi = int(args.hi, 0)
    elf = Elf(args.elf)
    image = Image(elf)
    starts, intervals = load_known(args.known)
    prologues = find_prologues(image, lo, hi, intervals)
    wanted = set(prologues)
    print(f"prologos de hueco: {len(prologues)}")

    if args.volcar_tabla:
        for texto in args.volcar_tabla:
            base = int(texto, 0)
            print(f"tabla 0x{base:08X}:")
            for i in range(64):
                value = image.word(base + 4 * i)
                if value == 0:
                    continue
                if image.is_code(value, lo, hi):
                    print(f"  {i:2d}  0x{value:08X}  codigo")
                else:
                    candidatos = [c for c in (base + value, base + 4 * i + value,
                                              0x08804000 + value, 0x08900000 + value,
                                              0x08920000 + value)
                                  if image.is_code(c, lo, hi)]
                    destino = f" candidatos={','.join(f'0x{c:08X}' for c in candidatos)}" if candidatos else ""
                    print(f"  {i:2d}  0x{value:08X}  otro{destino}")
        if args.check:
            return 0

    table_targets = {}
    tables = []
    data_targets = {}
    immediate_targets = {}
    if not args.solo_prologos:
        tables, table_targets = scan_jump_tables(image, lo, hi, wanted)
        print(f"tablas de salto: {len(tables)} ({len(table_targets)} destinos)")
        data_targets = scan_data_pointers(image, elf, lo, hi, wanted)
        print(f"punteros en datos: {len(data_targets)}")
        immediate_targets = scan_immediates(image, lo, hi, wanted)
        print(f"inmediatos lui+addiu/ori: {len(immediate_targets)}")

    boundaries = sorted(set(starts) | wanted)
    gap_end = {}
    for start, end in gaps(lo, hi, intervals):
        for address in range((start + 3) & ~3, end, 4):
            gap_end[address] = end

    rows = []
    for address in prologues:
        evidence = []
        if address in table_targets:
            evidence.append("tabla_salto")
        if address in data_targets:
            evidence.append("puntero_datos")
        if address in immediate_targets:
            evidence.append("inmediato")
        limit = next_boundary(address, boundaries, gap_end.get(address, hi),
                              args.max_size)
        info = analyze(image, address, limit, lo, hi)
        source = "prologo_hueco" if not evidence else evidence[0]
        rows.append({
            "name": f"sub_{address:08X}",
            "address": f"0x{address:08X}",
            "instructions": info["instructions"],
            "basic_blocks": info["basic_blocks"],
            "direct_calls": info["direct_calls"],
            "indirect_call_sites": info["indirect_call_sites"],
            "unsupported": info["unsupported"],
            "truncated": "true" if info["truncated"] else "false",
            "seed_source": source,
            "evidence": ";".join(evidence) if evidence else "solo_prologo",
            "table_addr": ";".join(f"0x{x:08X}" for x in table_targets.get(address, [])),
        })

    verified = [row for row in rows
                if row["evidence"] != "solo_prologo"
                and row["unsupported"] == 0
                and row["truncated"] == "false"]
    counts = collections.Counter()
    for row in rows:
        counts[row["evidence"]] += 1
    print("evidencia:", ", ".join(f"{k}={v}" for k, v in counts.most_common()))
    print(f"verificados (referencia + sin unsupported): {len(verified)}")
    print(f"instrucciones: todos={sum(int(r['instructions']) for r in rows)} "
          f"verificados={sum(int(r['instructions']) for r in verified)}")

    if args.json:
        os.makedirs(os.path.dirname(args.json) or ".", exist_ok=True)
        with open(args.json, "w") as fh:
            json.dump({
                "text_lo": f"0x{lo:08X}",
                "text_hi": f"0x{hi:08X}",
                "candidates": len(rows),
                "evidence": counts,
                "verified": len(verified),
                "tables": tables,
                "table_targets": {f"0x{k:08X}": v for k, v in table_targets.items()},
                "data_targets": {f"0x{k:08X}": v for k, v in data_targets.items()},
                "immediate_targets": {f"0x{k:08X}": v for k, v in immediate_targets.items()},
                "functions": rows,
            }, fh, indent=1)
        print(f"informe: {args.json}")

    if args.tablas_csv:
        coverage = table_coverage(image, tables, intervals, lo, hi)
        os.makedirs(os.path.dirname(args.tablas_csv) or ".", exist_ok=True)
        with open(args.tablas_csv, "w", newline="") as fh:
            writer = csv.DictWriter(fh, fieldnames=["jr", "table", "index",
                                                    "target", "owner"])
            writer.writeheader()
            writer.writerows(coverage)
        print(f"destinos de tabla dentro de funciones conocidas: {len(coverage)} "
              f"-> {args.tablas_csv}")
    if args.check:
        return 0
    if args.out and not rows:
        print("sin candidatos: no se escribe --out")
    elif args.out:
        os.makedirs(os.path.dirname(args.out) or ".", exist_ok=True)
        with open(args.out, "w", newline="") as fh:
            writer = csv.DictWriter(fh, fieldnames=list(rows[0].keys()))
            writer.writeheader()
            writer.writerows(rows)
        print(f"escrito: {args.out} ({len(rows)} filas)")
    if args.verified and not rows:
        print("sin candidatos: no se escribe --verified")
    elif args.verified:
        os.makedirs(os.path.dirname(args.verified) or ".", exist_ok=True)
        with open(args.verified, "w", newline="") as fh:
            writer = csv.DictWriter(fh, fieldnames=list(rows[0].keys()))
            writer.writeheader()
            writer.writerows(verified)
        print(f"escrito: {args.verified} ({len(verified)} filas)")
    if args.merge:
        if not args.known:
            raise SystemExit("--merge necesita al menos un --known")
        with open(args.known[0], newline="") as fh:
            reader = csv.DictReader(fh)
            base_fields = list(reader.fieldnames or [])
            base_rows = list(reader)
        seen = {row["address"] for row in base_rows}
        added = 0
        for row in verified:
            if row["address"] in seen:
                continue
            seen.add(row["address"])
            base_rows.append({key: row.get(key, "") for key in base_fields})
            added += 1
        os.makedirs(os.path.dirname(args.merge) or ".", exist_ok=True)
        with open(args.merge, "w", newline="") as fh:
            writer = csv.DictWriter(fh, fieldnames=base_fields)
            writer.writeheader()
            writer.writerows(base_rows)
        print(f"escrito: {args.merge} ({len(base_rows)} filas, +{added})")
    return 0


if __name__ == "__main__":
    sys.exit(main())

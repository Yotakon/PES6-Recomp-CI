#!/usr/bin/env python3
"""Extrae y analiza los overlays de PES 6 PSP (`over.afs`, contenedor MWo3).

Formato del contenedor (PSP, ULES00476)
=======================================

`over.afs` son trozos de 0x8000 B alineados a 0x8000. Los primeros 0x8000 B son
un arbol de bloques del propio contenedor (pares u32 offset/tamano que se
solapan; no hace falta para extraer). A partir de 0x8000 cada modulo empieza por
la firma `MWo3` y esta alineado a 0x8000:

    offset  tam  campo
    0x00     4   "MWo3"
    0x04     4   id (1..0x25; 0x23 = area4_dummy no esta en el fichero)
    0x08     4   load_addr (direccion de carga en RAM, 0x08800000-0x0A000000)
    0x0C     4   text_size
    0x10     4   data_size
    0x14     4   bss_size  (reserva extra; no se guarda en el fichero)
    0x18     4   end = load_addr + 0x40 + text_size + data_size
    0x1C     4   end (duplicado)
    0x20  0x40   nombre ASCII ("game.ovl")
    0x60  0x20   ceros
    0x80  ...    text[text_size] seguido de data[data_size]

En RAM el texto se copia en `load_addr` y los datos en
`load_addr + text_size + 0x40` (hay un hueco de 0x40 B entre ambos; lo confirman
los `lui/addiu` que apuntan a datos). El hueco no viaja en el fichero.

Los overlays comparten ventanas de carga (p. ej. `game.ovl` y `select.ovl`
cargan en 0x08D4E800), asi que una direccion sola es ambigua: el mapa de
funciones debe ir por modulo.

Uso
===

  ./extraer_overlays.py --afs over.afs -o analysis/ovl
  ./extraer_overlays.py --afs over.afs -o analysis/ovl --sin-analizar
  ./extraer_overlays.py --afs over.afs --listar
  ./extraer_overlays.py --afs over.afs -o analysis/ovl --con-psp-analyze
  ./extraer_overlays.py --afs over.afs -o analysis/ovl \
      --generar-aot profiles/pes6/overlays/generated
  ./extraer_overlays.py --afs over.afs --manifiesto-esperado esperado.json

`--generar-aot DIR` genera un corpus `psp_recomp --auto` por overlay, renombra
los simbolos para que no choquen entre modulos y escribe `registro_overlays.*`
(la carga la hace el host llamando a `registrar_overlay_aot`). Tambien escribe
`registro_overlays.json` como manifiesto (modulos esperados, generados,
faltantes y fallos) y falla si falta un modulo con codigo, salvo
`--permitir-faltantes`.

Salidas en `-o`:
  index.json/index.csv      metadatos de los 37 (36 presentes + area4_dummy)
  raw/<id>_<nombre>.bin     text+data tal cual
  elf/<nombre>.elf          ELF sintetico (text/data en sus direcciones reales)
  funciones.csv             mapa heuristico de funciones por overlay
  llamadas.csv              cada `jal` dentro de funcion (generado, ignorado)
  llamadas_cruzadas.csv     solo llamadas a otro overlay / datos / fuera
  main_a_ovl.csv            los `jal` del EBOOT que caen en overlays
  resumen.md                tablas y totales
  reports/<nombre>.json     solo con --con-psp-analyze (psp_analyze)

`raw/`, `elf/` y `reports/` son datos derivados del juego y estan ignorados por
git; `index.*`, `funciones.csv`, `llamadas.csv`, `main_a_ovl.csv` y
`resumen.md` solo contienen direcciones y metricas.
"""
import argparse
import bisect
import json
import os
import struct
import sys

AQUI = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, AQUI)

try:
    from elf_info import Elf
    from funciones import discover
except ImportError as exc:  # pragma: no cover
    sys.exit("faltan modulos de tools/: %s" % exc)

MAGIC = b"MWo3"
PAGE = 0x8000
CABECERA = 0x80
HUECO_DATOS = 0x40

# Rangos del ELF principal (ULES00476)
MAIN_TEXTO = (0x08804000, 0x08998A0C)
MAIN_STUBS = (0x08998A0C, 0x08999134)
RAM_PSP = (0x08800000, 0x0A000000)


class Overlay:
    def __init__(self, oid, name, offset, load, text, data, bss, end, end2,
                 span=None):
        self.id = oid
        self.name = name
        self.offset = offset
        self.load = load
        self.text_size = text
        self.data_size = data
        self.bss_size = bss
        self.end = end
        self.end2 = end2
        self.span = span
        self.present = True
        self.elf = None
        self.funcs = {}
        self.jals = []
        self.jal_total = 0
        self.main_targets = 0
        self.main_funcs = 0

    @property
    def text_base(self):
        # El cargador copia el fichero entero (cabecera MWo3 de 0x80 B + texto +
        # datos, contiguos) a `load`: el texto empieza en load+0x80.
        # Evidencia (RAM de PPSSPP a los 14 s, bootset): los destinos de los jal
        # del modulo caen en prologos con base load+0x80 (29/41) y no con
        # load+0x40 (1/41), y la tabla de saltos queda en load+0x80+offset.
        return self.load + CABECERA

    @property
    def data_addr(self):
        return self.text_base + self.text_size

    @property
    def text_end(self):
        return self.text_base + self.text_size

    @property
    def data_end(self):
        return self.data_addr + self.data_size

    @property
    def bss_end(self):
        return self.data_end + self.bss_size

    def estado(self):
        if not self.present:
            return "ausente"
        if self.text_size == 0:
            return "vacio"
        if self.text_size <= 0x40 and not self._texto_es_codigo():
            return "datos+heap" if self.bss_size > 0x10000 else "datos"
        if self.bss_size and self.text_size <= 0x40:
            return "datos+heap"
        return "codigo"

    def _texto_es_codigo(self):
        """True si el inicio del texto parece codigo y no una tabla de punteros."""
        if self.elf is None or self.text_size < 4:
            return False
        w = struct.unpack_from("<I", self.elf.d, self.elf.section(".text")["off"])[0]
        return w != 0 and not (RAM_PSP[0] <= w < RAM_PSP[1])

    def to_dict(self):
        return {
            "id": self.id,
            "name": self.name,
            "present": self.present,
            "offset": self.offset,
            "load": self.load,
            "text_size": self.text_size,
            "data_size": self.data_size,
            "bss_size": self.bss_size,
            "data_addr": self.data_addr,
            "end": self.end,
            "span": self.span,
            "tipo": self.estado(),
        }


def parse_afs(data, verbose=False):
    """Devuelve la lista de modulos MWo3 encontrados, validados."""
    overlays = []
    ids = {}
    for off in range(0, len(data) - CABECERA, PAGE):
        if data[off:off + 4] != MAGIC:
            continue
        campos = struct.unpack_from("<8I", data, off)
        _, oid, load, text, dsize, bss, end, end2 = campos
        if not (1 <= oid <= 0x40):
            continue
        if not (RAM_PSP[0] <= load < RAM_PSP[1]):
            continue
        nombre = data[off + 0x20:off + 0x60].split(b"\0")[0]
        try:
            nombre = nombre.decode("ascii")
        except UnicodeDecodeError:
            continue
        if not nombre.endswith(".ovl"):
            continue
        if off + CABECERA + text + dsize > len(data):
            continue
        if end != load + HUECO_DATOS + text + dsize:
            if verbose:
                print("aviso: fin incoherente en %s (%08X != %08X)"
                      % (nombre, end, load + HUECO_DATOS + text + dsize),
                      file=sys.stderr)
        if oid in ids:
            print("aviso: id %#x repetido (%s y %s)" % (oid, ids[oid], nombre),
                  file=sys.stderr)
        ids[oid] = nombre
        overlays.append(Overlay(oid, nombre, off, load, text, dsize, bss,
                                end, end2))
    overlays.sort(key=lambda o: o.id)
    # tamano ocupado: hasta el siguiente MWo3 en el fichero (no por id)
    por_offset = sorted(overlays, key=lambda o: o.offset)
    for i, ov in enumerate(por_offset):
        fin = (por_offset[i + 1].offset if i + 1 < len(por_offset)
               else len(data))
        ov.span = fin - ov.offset
    return overlays


def leer_eboot(path):
    """Nombres y direcciones que declara el ELF principal (incluye area4_dummy)."""
    if not path or not os.path.exists(path):
        return {}
    e = Elf(path)
    out = {}
    for s in e.sections():
        if s["addr"] and (s["name"].endswith(".ovl")
                          or s["name"].endswith("_dummy")):
            out[s["name"]] = s["addr"]
    return out


def completa_con_eboot(overlays, declarados):
    """Anade los declarados en el EBOOT que no estan en over.afs."""
    presentes = {o.name for o in overlays}
    siguiente = max((o.id for o in overlays), default=0) + 1
    # area4_dummy es el unico hueco real y comparte ventana con ime.ovl
    huecos = [n for n in declarados if n not in presentes]
    for nombre in sorted(huecos):
        oid = 0x23 if nombre.startswith("area4") else siguiente
        siguiente = max(siguiente, oid + 1)
        ov = Overlay(oid, nombre, -1, declarados[nombre], 0, 0, 0, 0, 0, 0)
        ov.present = False
        overlays.append(ov)
    overlays.sort(key=lambda o: o.id)
    return overlays


def construir_elf(ov, data_ref):
    """ELF32 MIPS con .text y .data en sus direcciones reales."""
    base = ov.offset + CABECERA
    text = data_ref[base:base + ov.text_size]
    data = data_ref[base + ov.text_size:base + ov.text_size + ov.data_size]

    # Si el texto empieza por un puntero, no es una funcion: no sembrar entry.
    entry = ov.text_base
    if text:
        w = struct.unpack_from("<I", text, 0)[0]
        if w == 0 or RAM_PSP[0] <= w < RAM_PSP[1]:
            entry = 0

    shstr = b"\0.text\0.data\0.shstrtab\0"
    off_text = 0x100
    off_data = off_text + len(text)
    off_shstr = (off_data + len(data) + 15) & ~15
    shoff = (off_shstr + len(shstr) + 15) & ~15
    ehsize = 52
    phentsize = 32
    shentsize = 40
    phnum = 2
    shnum = 4
    ident = b"\x7fELF\x01\x01\x01" + b"\0" * 9
    eh = struct.pack("<16sHHIIIIIHHHHHH", ident, 2, 8, 1, entry, ehsize, shoff,
                     0x10A23001, ehsize, phentsize, phnum, shentsize, shnum, 3)
    ph_text = struct.pack("<IIIIIIII", 1, off_text, ov.text_base, ov.text_base,
                          len(text), len(text), 5, 0x1000)
    ph_data = struct.pack("<IIIIIIII", 1, off_data, ov.data_addr, ov.data_addr,
                          len(data), len(data), 6, 0x1000)

    def sh(name, typ, flags, addr, off, size, align):
        return struct.pack("<IIIIIIIIII", name, typ, flags, addr, off, size,
                           0, 0, align, 0)

    out = bytearray(eh + ph_text + ph_data)
    out += b"\0" * (off_text - len(out))
    out += text + data
    out += b"\0" * (off_shstr - len(out))
    out += shstr
    out += b"\0" * (shoff - len(out))
    out += sh(0, 0, 0, 0, 0, 0, 0)
    out += sh(1, 1, 6, ov.text_base, off_text, len(text), 0x1000)
    out += sh(7, 1, 3, ov.data_addr, off_data, len(data), 0x1000)
    out += sh(19, 3, 0, 0, off_shstr, len(shstr), 1)

    ov._entry_sembrado = entry != 0
    return bytes(out), text + data


def clasificar(ov, target, overlays):
    """Clasifica un destino de `jal` respecto al overlay actual."""
    if ov.text_base <= target < ov.text_end:
        return "local_texto", ""
    if ov.data_addr <= target < ov.data_end:
        return "local_datos", ""
    if ov.data_end <= target < ov.bss_end:
        return "local_bss", ""
    if MAIN_TEXTO[0] <= target < MAIN_TEXTO[1]:
        return "principal", ""
    if MAIN_STUBS[0] <= target < MAIN_STUBS[1]:
        return "stub_import", ""
    texto = [o.name for o in overlays
             if o.present and o.text_base <= target < o.text_end]
    if texto:
        return "otro_ovl_texto", ",".join(texto)
    datos = [o.name for o in overlays
             if o.present and o.data_addr <= target < o.data_end]
    if datos:
        return "otro_ovl_datos", ",".join(datos)
    bss = [o.name for o in overlays
           if o.present and o.data_end <= target < o.bss_end]
    if bss:
        return "otro_ovl_bss", ",".join(bss)
    return "fuera", ""


def escanear_jal(texto, load):
    """[(desde, destino)] de los `jal` del bloque de texto."""
    out = []
    for i in range(0, len(texto) - 3, 4):
        w = struct.unpack_from("<I", texto, i)[0]
        if (w >> 26) == 3:
            desde = load + i
            destino = ((desde + 4) & 0xF0000000) | ((w & 0x03FFFFFF) << 2)
            out.append((desde, destino))
    return out


def analizar_overlay(ov, overlays, data_ref, prologos=True):
    elf_path = os.path.join(ov._elf_dir, ov.name.replace(".ovl", ".elf"))
    ov.elf = Elf(elf_path)
    ov.funcs, _ = discover(ov.elf, prologos=prologos,
                           usar_entry=getattr(ov, "_entry_sembrado", False))
    base = ov.offset + CABECERA
    texto = data_ref[base:base + ov.text_size]
    crudos = escanear_jal(texto, ov.text_base)
    ov.jal_total = len(crudos)
    intervalos = sorted((f["addr"], f["addr"] + f["size"])
                        for f in ov.funcs.values() if f["size"] > 0)
    inicios = [a for a, _ in intervalos]
    ov.jals = [j for j in crudos
               if _en_funcion(j[0], intervalos, inicios)]
    return ov


def _en_funcion(addr, intervalos, inicios):
    """True si la direccion cae dentro de una funcion descubierta."""
    i = bisect.bisect_right(inicios, addr) - 1
    return i >= 0 and addr < intervalos[i][1]


def escribir_csv(path, cabecera, filas):
    import csv
    with open(path, "w", newline="") as fh:
        w = csv.writer(fh, lineterminator="\n")
        w.writerow(cabecera)
        w.writerows(filas)


def cargar_aot(path):
    """Intervalos [inicio, fin) del corpus AOT (CSV de psp_analyze)."""
    if not path or not os.path.exists(path):
        return None
    import bisect
    import csv
    intervalos = []
    for r in csv.DictReader(open(path)):
        try:
            a = int(r["address"], 0)
            n = int(r.get("instructions") or 0)
        except (KeyError, ValueError):
            continue
        intervalos.append((a, a + n * 4))
    intervalos.sort()
    return (intervalos, [x[0] for x in intervalos])


def en_aot(addr, aot):
    if not aot:
        return False
    import bisect
    intervalos, inicios = aot
    i = bisect.bisect_right(inicios, addr) - 1
    return i >= 0 and addr < intervalos[i][1]


def resumen_md(overlays, filas_func, filas_llam, filas_main, totales):
    L = []
    L.append("# Overlays de PES 6 PSP (ULES00476)\n")
    L.append("Generado por `tools/extraer_overlays.py`. Los bytes de los modulos")
    L.append("no se versionan; este resumen solo tiene direcciones y metricas.\n")
    L.append("## Contenedor `over.afs`\n")
    L.append("- 36 modulos `MWo3` reales en el fichero; el 37 declarado por el")
    L.append("  EBOOT (`area4_dummy`, id 0x23) no tiene payload: es un alias de")
    L.append("  `ime.ovl`, que carga en la misma ventana (`0x090FD800`).")
    L.append("- Cabecera de 0x80 B por modulo: id, carga, tamanos de texto/datos/bss,")
    L.append("  fin y nombre. Texto en `load`, datos en `load + text + 0x40`.")
    L.append("- Varios overlays comparten direccion de carga; no coexisten. El mapa")
    L.append("  de funciones y el dispatch deben ir por modulo, no por direccion.\n")

    L.append("## Modulos\n")
    L.append("| id | overlay | carga | texto | datos | bss | tipo | funciones |")
    L.append(" insns | cob. | jal | main | main fn |")
    L.append("| ---: | --- | ---: | ---: | ---: | ---: | --- | ---: | ---: |")
    L.append(" ---: | ---: | ---: | ---: |")
    for ov in overlays:
        nf = len(ov.funcs)
        ins = sum(f["insns"] for f in ov.funcs.values())
        cob = (100.0 * sum(f["size"] for f in ov.funcs.values())
               / ov.text_size) if ov.text_size else 0.0
        L.append("| %d | `%s` | `0x%08X` | %d | %d | %d | %s | %d | %d |"
                 " %.1f%% | %d/%d | %d | %d |"
                 % (ov.id, ov.name, ov.load, ov.text_size, ov.data_size,
                    ov.bss_size, ov.estado(), nf, ins, cob, len(ov.jals),
                    ov.jal_total, ov.main_targets, ov.main_funcs))

    L.append("\n## Totales\n")
    L.append("- Modulos: %d presentes + %d ausente(s)."
             % (totales["presentes"], totales["ausentes"]))
    L.append("- Texto: %d B (%d instrucciones); datos: %d B; bss: %d B."
             % (totales["texto"], totales["texto"] // 4, totales["datos"],
                totales["bss"]))
    L.append("- Funciones heuristicas: %d; instrucciones cubiertas: %d (%.1f%%)."
             % (totales["funciones"], totales["insns"], totales["cobertura"]))
    L.append("- `jal` dentro de funciones de overlays: %d (de %d `jal` en todo"
             " el texto, el resto son datos/tablas). Locales %d, al ELF"
             " principal %d, a stubs %d, a texto de otro overlay %d,"
             " sospechosos %d."
             % (totales["jals"], totales["jals_total"],
                totales["jals_local"],
                totales["jals_principal"], totales["jals_stub"],
                totales["jals_otro_texto"], totales["jals_sospechosos"]))
    L.append("- `jal` del EBOOT fuera de `.text`/stubs: %d destinos, de ellos"
             " %d desde el corpus AOT. %d caen en texto de overlay y %d"
             " coinciden con una funcion descubierta."
             % (totales["main_destinos"], totales["main_aot"],
                totales["main_en_texto"], totales["main_resueltos"]))
    L.append("- De los destinos llamados desde AOT, %d tienen funcion conocida"
             " en algun overlay." % totales["main_aot_resueltos"])
    L.append("- Correccion: las 435 de `ESTADO.md` son sitios de llamada"
             " indirecta de `psp_analyze`, no destinos `jal`; el total real"
             " depende de si se cuenta todo `.text` o solo el corpus AOT.")

    L.append("\n## Destinos de `jal` del EBOOT en overlays\n")
    L.append("Solo se cuentan destinos fuera de `.text`/stubs. `candidatos` son")
    L.append("los overlays cuya ventana contiene la direccion; como comparten")
    L.append("base, hay que resolver con el modulo activo. `aot` indica cuantas")
    L.append("llamadas salen del corpus AOT actual (las que bloquean el port).\n")
    L.append("| destino | veces | aot | candidatos | funcion | zona |")
    L.append("| ---: | ---: | ---: | --- | --- | --- |")
    for f in filas_main[:80]:
        L.append("| `0x%08X` | %d | %d | %s | %s | %s |"
                 % (f[1], f[0], f[5], f[2], f[3], f[4]))
    if len(filas_main) > 80:
        L.append("| ... | | | (%d mas en `main_a_ovl.csv`) | | |"
                 % (len(filas_main) - 80))

    L.append("\n## Metodo\n")
    L.append("- Funciones: semillas `jal`, punteros en `.data`, pares `lui/addiu`")
    L.append("  y prologos `addiu sp,sp,-N`; desensamblado con capstone hasta")
    L.append("  terminador (`jr $ra`, `j`, `jr`) sin invadir otra semilla.")
    L.append("- Un modulo cuyo texto empieza por 0 o por un puntero se trata como")
    L.append("  stub/datos: no se siembra la direccion de carga como funcion.")
    L.append("- Cobertura por debajo del 100%% en modulos con datos embebidos o")
    L.append("  tablas de salto: igual que en el ELF principal, hay huecos.")
    L.append("")
    return "\n".join(L)


def _slug(nombre):
    return nombre.replace(".ovl", "").replace("-", "_")


def _reparar_entry(texto):
    """Declara local_pc/entry_id si el generador los usa sin declararlos.

    En unidades sin tabla de entradas, psp_recomp emite `LOCAL_DISPATCH` y
    `local_pc = jump_target` pero omite las declaraciones (bug del generador).
    """
    import re
    if "(void)direct_entry_id;" not in texto:
        return texto
    m = re.search(r"void\s+\w+_entry\s*\([^)]*\)\s*\{", texto)
    if m is None:
        return texto
    ini = m.end()
    ld = texto.find("LOCAL_DISPATCH:", ini)
    if ld < 0:
        return texto
    if "std::uint32_t local_pc" in texto[ini:ld]:
        return texto
    return re.sub(
        r"^([ \t]*)\(void\)direct_entry_id;[ \t]*\n",
        r"\1(void)direct_entry_id;\n"
        r"\1std::uint32_t local_pc = ctx.pc;\n"
        r"\1std::uint32_t entry_id = direct_entry_id;\n",
        texto, count=1, flags=re.M)


def _renombrar_unidad(directorio, slug):
    """Renombra simbolos de una parte --auto para que no choquen entre overlays.

    psp_recomp ya recibe --slug, asi que los simbolos psp_func_/psp_body_ salen
    con el prefijo del modulo. Las expresiones sin slug se cubren igualmente
    para corpus antiguos o invocaciones manuales. El prefijo `psp_func_` se
    conserva porque Runtime::register_function lo usa para marcar la entrada
    como encadenable.
    """
    import glob
    import re
    patrones = [
        (re.compile(r"psp_func_([0-9A-F]{8})\b"), r"psp_func_ovl_%s_\1" % slug),
        (re.compile(r"psp_body_([0-9A-F]{8})\b"), r"psp_body_ovl_%s_\1" % slug),
        (re.compile(r"register_generated_part_(\d+)"),
         r"register_generated_part_ovl_%s_\1" % slug),
        (re.compile(r"register_generated_unit_(\d+)"), r"ovl_%s_reg_\1" % slug),
        (re.compile(r"register_generated_functions"), r"ovl_%s_register" % slug),
        # corpus anterior (una unidad = recomp_unit_NNNN)
        (re.compile(r"recomp_unit_(\d+)"), r"recomp_unit_ovl_%s_\1" % slug),
    ]
    for ruta in glob.glob(os.path.join(directorio, "*.cpp")) + \
            glob.glob(os.path.join(directorio, "*.hpp")):
        with open(ruta) as fh:
            texto = fh.read()
        texto = _reparar_entry(texto)
        for patron, reemplazo in patrones:
            texto = patron.sub(reemplazo, texto)
        # El registro denso asume una unica base/span; con overlays se desactiva
        # a proposito y se usa la tabla exacta de registro_function.
        texto = re.sub(r"^[ \t]*runtime\.register_generated_unit\([^\n]*\n",
                       "", texto, flags=re.M)
        with open(ruta, "w") as fh:
            fh.write(texto)


def _semillas_desde_main(ov, main_csv=None):
    """Semillas mínimas: load + destinos del EBOOT que caen en este overlay."""
    import csv
    out = {ov.text_base}
    ruta = main_csv or "analysis/ovl/main_a_ovl.csv"
    if os.path.exists(ruta):
        for r in csv.DictReader(open(ruta)):
            try:
                t = int(r["target"], 16)
            except (KeyError, ValueError):
                continue
            if ov.text_base <= t < ov.text_end:
                out.add(t)
    return sorted(out)


def _semillas_prologos(elf_path, ov):
    """Direcciones del texto con `addiu $sp,$sp,-N` (prologo de funcion)."""
    with open(elf_path, "rb") as fh:
        blob = fh.read(0x100 + ov.text_size)
    texto = blob[0x100:0x100 + ov.text_size]
    out = set()
    for i in range(0, len(texto) - 3, 4):
        w = struct.unpack_from("<I", texto, i)[0]
        if (w & 0xFFFF8000) == 0x27BD8000 and w != 0x27BD0000:
            out.add(ov.text_base + i)
    return out


def necesita_aot(ov):
    """True solo para modulos presentes con texto de codigo (no datos/heap)."""
    return ov.present and ov.text_size > 0x40 and ov.estado() == "codigo"


def manifiesto_esperado(overlays):
    """Lista machine-readable de los modulos que deben tener AOT.

    La usa el workflow para comparar con el manifiesto generado sin fiarse del
    propio corpus cacheado.
    """
    codigo = [o for o in overlays if necesita_aot(o)]
    return {
        "version": 2,
        "total_modulos": len(overlays),
        "modulos_codigo": len(codigo),
        "modulos": [{"overlay": o.name, "slug": _slug(o.name),
                     "load": o.load, "text_size": o.text_size}
                    for o in codigo],
        "datos": [o.name for o in overlays
                  if o.present and not necesita_aot(o)],
        "ausentes": [o.name for o in overlays if not o.present],
    }


def generar_aot(overlays, destino, psp_recomp, span, verbose=False,
                semillas_main=False, solo=False, permitir_faltantes=False,
                semillas_main_overlays=(), main_csv=None):
    """Genera un corpus --auto por overlay y el registro de carga por modulo.

    Verifica que TODOS los modulos con codigo queden generados y escribe
    `registro_overlays.json` como manifiesto. Con `permitir_faltantes=False`
    (por defecto) aborta si falta alguno: el artefacto no puede quedarse sin
    overlays en silencio.
    """
    import glob
    import shutil
    import subprocess
    import time

    if not os.path.exists(psp_recomp):
        sys.exit("falta %s: compila psp_recomp" % psp_recomp)
    os.makedirs(destino, exist_ok=True)

    esperados = [ov for ov in overlays if necesita_aot(ov)]
    esperados_slugs = {_slug(o.name) for o in esperados}
    # Limpia restos de una generacion interrumpida (sin overlay.json) y, en
    # modo completo, modulos que ya no existen (p. ej. de un --solo anterior).
    for ruta in glob.glob(os.path.join(destino, "*")):
        if not os.path.isdir(ruta):
            continue
        if not os.path.exists(os.path.join(ruta, "overlay.json")):
            shutil.rmtree(ruta, ignore_errors=True)
        elif not solo and os.path.basename(ruta) not in esperados_slugs:
            print("[ovl] poda de modulo obsoleto: %s"
                  % os.path.basename(ruta), file=sys.stderr)
            shutil.rmtree(ruta, ignore_errors=True)

    reducidos = {n.strip() for n in semillas_main_overlays if n.strip()}
    fallos = {}
    for ov in esperados:
        slug = _slug(ov.name)
        salida = os.path.join(destino, slug)
        if os.path.isdir(salida):
            shutil.rmtree(salida)
        elf = os.path.join(ov._elf_dir, slug + ".elf")
        if not os.path.exists(elf):
            fallos[ov.name] = "sin ELF sintetico"
            continue
        semillas = os.path.join(salida, "seeds.txt")
        os.makedirs(salida, exist_ok=True)
        reducido = semillas_main or ov.name in reducidos
        if reducido:
            # Semillas del EBOOT + prologos `addiu sp,sp,-N` del texto: sin
            # capstone y en <1 s. En game.ovl recupera ~3.000 funciones que
            # solo se alcanzan por punteros (+12 % de instrucciones).
            direcciones = sorted(set(_semillas_desde_main(ov, main_csv))
                                 | _semillas_prologos(elf, ov))
        else:
            # Las funciones heuristicas se completan con los destinos que el
            # EBOOT llama dentro del overlay: hojas diminutas (`lui; jr ra; sb`)
            # no las detecta la heuristica y quedaban sin AOT
            # (`No recompiled function registered at 0x08AB4470`).
            direcciones = sorted(set(ov.funcs) | set(_semillas_desde_main(ov, main_csv)))
        if direcciones:
            with open(semillas, "w") as fh:
                for addr in direcciones:
                    fh.write("0x%08X\n" % addr)
        cmd = [psp_recomp, elf, "--auto", salida, "0x%08X" % ov.text_base,
               str(span)]
        if direcciones:
            cmd.append(semillas)
        cmd.extend(["--slug", slug])
        if verbose:
            print("AOT %s (%d semillas%s)"
                  % (ov.name, len(direcciones),
                     ", reducidas" if reducido else ""), file=sys.stderr)
        inicio = time.time()
        res = subprocess.run(cmd, stdout=subprocess.PIPE,
                             stderr=subprocess.STDOUT, text=True)
        segundos = int(round(time.time() - inicio))
        if res.returncode != 0:
            print("aviso: psp_recomp fallo en %s:\n%s"
                  % (ov.name, res.stdout[-800:]), file=sys.stderr)
            fallos[ov.name] = "psp_recomp rc=%d" % res.returncode
            shutil.rmtree(salida, ignore_errors=True)
            continue
        partes = len(glob.glob(os.path.join(salida, "generated_part_*.cpp")))
        unidades = 0
        informe = os.path.join(salida, "auto_codegen_report.json")
        if os.path.exists(informe):
            try:
                with open(informe) as fh:
                    unidades = int(json.load(fh).get("translation_units", 0))
            except (OSError, ValueError):
                unidades = 0
        if unidades == 0:
            # Fallback independiente del informe.
            for parte in glob.glob(os.path.join(salida, "generated_part_*.cpp")):
                unidades += open(parte, encoding="utf-8").read().count(
                    "runtime.register_generated_unit(")
        if partes == 0 or unidades == 0:
            fallos[ov.name] = "0 unidades/partes generadas"
            shutil.rmtree(salida, ignore_errors=True)
            continue
        _renombrar_unidad(salida, slug)
        with open(os.path.join(salida, "overlay.json"), "w") as fh:
            json.dump({"overlay": ov.name, "slug": slug, "load": ov.load,
                       "text_base": ov.text_base, "partes": partes,
                       "unidades": unidades, "semillas": len(direcciones),
                       "semillas_reducidas": reducido, "segundos": segundos},
                      fh, indent=1)
        print("[ovl] %-24s %2d partes %5d unidades %5d s%s"
              % (ov.name, partes, unidades, segundos,
                 " (semillas main)" if reducido else ""))

    # El registro se construye con TODOS los modulos ya generados, para que
    # generar uno a uno no borre los anteriores.
    generados = []
    for ruta in sorted(glob.glob(os.path.join(destino, "*", "overlay.json"))):
        with open(ruta) as fh:
            g = json.load(fh)
        carpeta = os.path.dirname(ruta)
        if not glob.glob(os.path.join(carpeta, "generated_part_*.cpp")):
            fallos.setdefault(g["overlay"], "sin partes tras el registro")
            continue
        if not os.path.exists(os.path.join(carpeta, "generated_registry.cpp")):
            fallos.setdefault(g["overlay"], "sin generated_registry.cpp")
            continue
        generados.append(g)
    generados.sort(key=lambda g: g["slug"])
    generados_slugs = {g["slug"] for g in generados}
    faltantes = sorted(o.name for o in esperados
                       if _slug(o.name) not in generados_slugs)

    # registro de carga: un unico punto para el dispatcher de overlays
    hpp = os.path.join(destino, "registro_overlays.hpp")
    cpp = os.path.join(destino, "registro_overlays.cpp")
    with open(hpp, "w") as fh:
        fh.write("#pragma once\n\n")
        fh.write("namespace psprecomp {\nclass Runtime;\n\n")
        for g in generados:
            fh.write("void ovl_%s_register(Runtime &);\n" % g["slug"])
        fh.write("\nbool registrar_overlay_aot(Runtime &, const char *nombre);\n")
        fh.write("} // namespace psprecomp\n")
    with open(cpp, "w") as fh:
        fh.write('#include "registro_overlays.hpp"\n')
        fh.write('#include "psprecomp/runtime.hpp"\n')
        fh.write("#include <cstring>\n\n")
        fh.write("namespace psprecomp {\n")
        fh.write("bool registrar_overlay_aot(Runtime &rt, const char *nombre) {\n")
        fh.write("    if (nombre == nullptr) return false;\n")
        for g in generados:
            fh.write('    if (std::strcmp(nombre, "%s") == 0) { '
                     "ovl_%s_register(rt); return true; }\n"
                     % (g["slug"], g["slug"]))
        fh.write("    return false;\n}\n} // namespace psprecomp\n")

    # Manifiesto: lo consume el workflow para comprobar el corpus cacheado y
    # para saber que modulo falta (y por que) sin releer el .afs.
    manifiesto = {
        "version": 2,
        "span": span,
        "total_modulos": len(overlays),
        "modulos_codigo": len(esperados),
        "generados": len(generados),
        "partes": sum(g.get("partes", 0) for g in generados),
        "unidades": sum(g["unidades"] for g in generados),
        "semillas_main_global": bool(semillas_main),
        "semillas_main_overlays": sorted(reducidos),
        "faltantes": faltantes,
        "fallos": {k: fallos[k] for k in faltantes if k in fallos},
        "overlays": generados,
    }
    with open(os.path.join(destino, "registro_overlays.json"), "w") as fh:
        json.dump(manifiesto, fh, indent=1)
    print("[ovl] %d modulos AOT (%d/%d con codigo), %d partes, %d unidades -> %s"
          % (len(generados), len(generados), len(esperados),
             manifiesto["partes"], manifiesto["unidades"], destino))
    print("[ovl] manifiesto: %s"
          % os.path.join(destino, "registro_overlays.json"))
    if faltantes:
        print("[ovl] FALTAN %d modulos: %s"
              % (len(faltantes), ", ".join(
                  "%s (%s)" % (n, fallos.get(n, "?")) for n in faltantes)),
              file=sys.stderr)
        if not permitir_faltantes:
            sys.exit("AOT de overlays incompleto: %d/%d modulos"
                     % (len(generados), len(esperados)))
    return generados


def main():
    ap = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--afs", required=True, help="over.afs de PES 6 PSP")
    ap.add_argument("-o", "--salida", default="analysis/ovl",
                    help="directorio de salida (por defecto analysis/ovl)")
    ap.add_argument("--eboot", default="assets/pes6_EBOOT.ELF",
                    help="ELF principal para completar los 37 y validar cargas")
    ap.add_argument("--listar", action="store_true",
                    help="solo lista los modulos y sale")
    ap.add_argument("--solo", default=None,
                    help="procesa solo este overlay (pruebas; p. ej. game.ovl)")
    ap.add_argument("--sin-analizar", action="store_true",
                    help="extrae pero no descubre funciones")
    ap.add_argument("--sin-prologos", action="store_true",
                    help="no siembra prologos (mas rapido, menos cobertura)")
    ap.add_argument("--aot-csv",
                    default="profiles/pes6/analysis/pes6_functions_aot.csv",
                    help="CSV del corpus AOT para separar las llamadas que "
                         "bloquean el port")
    ap.add_argument("--generar-aot", default=None, metavar="DIR",
                    help="genera AOT por overlay en DIR (p. ej. "
                         "profiles/pes6/overlays/generated)")
    ap.add_argument("--semillas-main", action="store_true",
                    help="siembra solo load + destinos del EBOOT en el overlay "
                         "(rapido; util para game.ovl)")
    ap.add_argument("--semillas-main-overlays", default="",
                    help="lista separada por comas de overlays que usan "
                         "semillas reducidas (p. ej. 'game.ovl')")
    ap.add_argument("--permitir-faltantes", action="store_true",
                    help="no falla si algun modulo con codigo no se genera "
                         "(por defecto el corpus debe estar completo)")
    ap.add_argument("--manifiesto-esperado", default=None, metavar="JSON",
                    help="escribe la lista de modulos que deben tener AOT y sale")
    ap.add_argument("--psp-recomp", default="build/psprecomp/psp_recomp",
                    help="binario psp_recomp para --generar-aot")
    ap.add_argument("--span", default="0x20000",
                    help="tamano de unidad de psp_recomp --auto (0x20000)")
    ap.add_argument("--con-psp-analyze", action="store_true",
                    help="ejecuta tambien psp_analyze sobre cada ELF")
    ap.add_argument("--psp-analyze", default="build/psprecomp/psp_analyze",
                    help="ruta a psp_analyze")
    ap.add_argument("-v", "--verbose", action="store_true")
    a = ap.parse_args()

    data = open(a.afs, "rb").read()
    overlays = parse_afs(data, a.verbose)
    declarados = leer_eboot(a.eboot)
    if declarados:
        overlays = completa_con_eboot(overlays, declarados)
    if not overlays:
        sys.exit("no se encontro ningun modulo MWo3 en %s" % a.afs)
    if a.solo:
        overlays = [o for o in overlays if o.name == a.solo]
        if not overlays:
            sys.exit("no existe el overlay %s" % a.solo)

    if a.manifiesto_esperado:
        man = manifiesto_esperado(overlays)
        with open(a.manifiesto_esperado, "w") as fh:
            json.dump(man, fh, indent=1)
        print("[ovl] esperados: %d/%d modulos con codigo (%d de datos/heap, "
              "%d ausentes)"
              % (man["modulos_codigo"], man["total_modulos"],
                 len(man["datos"]), len(man["ausentes"])))
        return 0

    if a.listar:
        print("%3s %-28s %-10s %8s %8s %8s %s"
              % ("id", "overlay", "carga", "texto", "datos", "bss", "tipo"))
        for ov in overlays:
            print("%3d %-28s 0x%08X %8d %8d %8d %s"
                  % (ov.id, ov.name, ov.load, ov.text_size, ov.data_size,
                     ov.bss_size, ov.estado()))
        print("-- %d modulos (%d presentes; %d con codigo, %d de datos/heap)"
              % (len(overlays), sum(1 for o in overlays if o.present),
                 sum(1 for o in overlays if necesita_aot(o)),
                 sum(1 for o in overlays
                     if o.present and not necesita_aot(o))))
        return 0

    outdir = a.salida
    raw_dir = os.path.join(outdir, "raw")
    elf_dir = os.path.join(outdir, "elf")
    rep_dir = os.path.join(outdir, "reports")
    for d in (outdir, raw_dir, elf_dir):
        os.makedirs(d, exist_ok=True)
    if a.con_psp_analyze:
        os.makedirs(rep_dir, exist_ok=True)

    filas_func = []
    filas_llam = []
    total_texto = total_datos = total_bss = 0
    total_func = total_insns = total_jals = total_jal_raw = 0
    cnt = {"local_texto": 0, "principal": 0, "stub_import": 0,
           "otro_ovl_texto": 0, "local_datos": 0, "local_bss": 0,
           "otro_ovl_datos": 0, "otro_ovl_bss": 0, "fuera": 0}

    for ov in overlays:
        if not ov.present:
            continue
        elf_bytes, plano = construir_elf(ov, data)
        nombre_base = ov.name.replace(".ovl", "")
        with open(os.path.join(raw_dir, "%02d_%s.bin" % (ov.id, nombre_base)),
                  "wb") as fh:
            fh.write(plano)
        elf_path = os.path.join(elf_dir, nombre_base + ".elf")
        with open(elf_path, "wb") as fh:
            fh.write(elf_bytes)
        ov._elf_dir = elf_dir
        total_texto += ov.text_size
        total_datos += ov.data_size
        total_bss += ov.bss_size

        if not a.sin_analizar:
            analizar_overlay(ov, overlays, data, prologos=not a.sin_prologos)
            for f in ov.funcs.values():
                filas_func.append((ov.name, "0x%08X" % f["addr"], f["size"],
                                   f["insns"], f["term"], f["reason"]))
            total_func += len(ov.funcs)
            total_insns += sum(f["insns"] for f in ov.funcs.values())
            total_jal_raw += ov.jal_total
            for desde, destino in ov.jals:
                tipo, cands = clasificar(ov, destino, overlays)
                filas_llam.append((ov.name, "0x%08X" % desde,
                                   "0x%08X" % destino, tipo, cands))
                total_jals += 1
                cnt[tipo] = cnt.get(tipo, 0) + 1
            if a.con_psp_analyze:
                import subprocess
                ruta = os.path.join(rep_dir, nombre_base + ".json")
                subprocess.run([a.psp_analyze, elf_path, ruta], check=False,
                               stdout=subprocess.DEVNULL,
                               stderr=subprocess.DEVNULL)
                if os.path.exists(ruta):
                    rep = json.load(open(ruta))
                    ov.psp = rep["automatic_analysis"]

    # destinos del EBOOT que no caen en .text/stubs
    filas_main = []
    main_destinos = main_aot = main_en_texto = main_resueltos = 0
    main_aot_resueltos = 0
    aot = cargar_aot(a.aot_csv)
    if os.path.exists(a.eboot):
        em = Elf(a.eboot)
        t = em.section(".text")
        texto = em.d[t["off"]:t["off"] + t["size"]]
        destinos = {}
        for desde, destino in escanear_jal(texto, t["addr"]):
            if MAIN_TEXTO[0] <= destino < MAIN_TEXTO[1]:
                continue
            if MAIN_STUBS[0] <= destino < MAIN_STUBS[1]:
                continue
            veces, desde_aot = destinos.get(destino, (0, 0))
            destinos[destino] = (veces + 1, desde_aot + en_aot(desde, aot))
        main_destinos = len(destinos)
        main_aot = sum(1 for v, f in destinos.values() if f > 0)
        for destino in sorted(destinos):
            veces, desde_aot = destinos[destino]
            cands = [o for o in overlays
                     if o.present and o.load <= destino < o.bss_end]
            if not cands:
                continue
            func = []
            zona = []
            en_texto = False
            for o in cands:
                if destino in o.funcs:
                    func.append(o.name)
                if destino < o.text_end:
                    zona.append("texto")
                    en_texto = True
                    o.main_targets += 1
                    if destino in o.funcs:
                        o.main_funcs += 1
                elif destino < o.data_end:
                    zona.append("datos")
                else:
                    zona.append("bss")
            if en_texto:
                main_en_texto += 1
            if func:
                main_resueltos += 1
                if desde_aot:
                    main_aot_resueltos += 1
            filas_main.append((veces, destino,
                               ",".join(o.name for o in cands),
                               ",".join(func) or "-",
                               ",".join(sorted(set(zona))) or "-",
                               desde_aot))

    if a.generar_aot:
        if a.sin_analizar:
            sys.exit("--generar-aot necesita el mapa de funciones (sin "
                     "--sin-analizar)")
        # Los destinos EBOOT->overlay deben existir antes de elegir semillas
        # (en un modo --solo el CSV de salida aun no se habia escrito).
        os.makedirs(outdir, exist_ok=True)
        escribir_csv(os.path.join(outdir, "main_a_ovl.csv"),
                     ["veces", "target", "candidatos", "funcion", "zona",
                      "desde_aot"],
                     [(f[0], "0x%08X" % f[1], f[2], f[3], f[4], f[5])
                      for f in filas_main])
        generar_aot(overlays, a.generar_aot, a.psp_recomp,
                    int(a.span, 0), a.verbose, a.semillas_main,
                    solo=bool(a.solo),
                    permitir_faltantes=a.permitir_faltantes,
                    semillas_main_overlays=a.semillas_main_overlays.split(","),
                    main_csv=os.path.join(outdir, "main_a_ovl.csv"))

    # indices
    with open(os.path.join(outdir, "index.json"), "w") as fh:
        json.dump({"juego": "ULES00476", "afs": os.path.basename(a.afs),
                   "overlays": [o.to_dict() for o in overlays]}, fh, indent=1)
    escribir_csv(os.path.join(outdir, "index.csv"),
                 ["id", "overlay", "presente", "offset", "load", "texto",
                  "datos", "bss", "fin", "span", "tipo", "main_targets",
                  "main_funcs"],
                 [(o.id, o.name, int(o.present), o.offset, "0x%08X" % o.load,
                   o.text_size, o.data_size, o.bss_size, "0x%08X" % o.end,
                   o.span, o.estado(), o.main_targets, o.main_funcs)
                  for o in overlays])

    if not a.sin_analizar:
        escribir_csv(os.path.join(outdir, "funciones.csv"),
                     ["overlay", "address", "size", "instructions", "term",
                      "seed"], filas_func)
        escribir_csv(os.path.join(outdir, "llamadas.csv"),
                     ["overlay", "from", "target", "tipo", "candidatos"],
                     filas_llam)
        escribir_csv(os.path.join(outdir, "llamadas_cruzadas.csv"),
                     ["overlay", "from", "target", "tipo", "candidatos"],
                     [f for f in filas_llam
                      if f[3] in ("otro_ovl_texto", "otro_ovl_datos",
                                  "otro_ovl_bss", "local_datos",
                                  "local_bss", "fuera")])
        escribir_csv(os.path.join(outdir, "main_a_ovl.csv"),
                     ["veces", "target", "candidatos", "funcion", "zona",
                      "desde_aot"],
                     [(f[0], "0x%08X" % f[1], f[2], f[3], f[4], f[5])
                      for f in filas_main])
        totales = {
            "presentes": sum(1 for o in overlays if o.present),
            "ausentes": sum(1 for o in overlays if not o.present),
            "texto": total_texto, "datos": total_datos, "bss": total_bss,
            "funciones": total_func, "insns": total_insns,
            "cobertura": (100.0 * total_insns * 4 / total_texto)
            if total_texto else 0.0,
            "jals": total_jals, "jals_total": total_jal_raw,
            "jals_local": cnt["local_texto"],
            "jals_principal": cnt["principal"],
            "jals_stub": cnt["stub_import"],
            "jals_otro_texto": cnt["otro_ovl_texto"],
            "jals_sospechosos": (cnt["local_datos"] + cnt["local_bss"]
                                 + cnt["otro_ovl_datos"]
                                 + cnt["otro_ovl_bss"] + cnt["fuera"]),
            "main_destinos": main_destinos, "main_aot": main_aot,
            "main_en_texto": main_en_texto,
            "main_resueltos": main_resueltos,
            "main_aot_resueltos": main_aot_resueltos,
        }
        with open(os.path.join(outdir, "resumen.md"), "w") as fh:
            fh.write(resumen_md(overlays, filas_func, filas_llam, filas_main,
                                totales))

    print("modulos %d (%d presentes) -> %s"
          % (len(overlays), sum(1 for o in overlays if o.present), outdir))
    print("texto %d B, datos %d B, bss %d B"
          % (total_texto, total_datos, total_bss))
    if not a.sin_analizar:
        print("funciones %d, instrucciones %d, jal %d (en funciones) de %d"
              % (total_func, total_insns, total_jals, total_jal_raw))
        print("  locales %d, principal %d, stubs %d, otro overlay %d, "
              "sospechosos %d"
              % (cnt["local_texto"], cnt["principal"], cnt["stub_import"],
                 cnt["otro_ovl_texto"],
                 cnt["local_datos"] + cnt["local_bss"] + cnt["otro_ovl_datos"]
                 + cnt["otro_ovl_bss"] + cnt["fuera"]))
        print("EBOOT fuera de .text: %d destinos (%d desde AOT), %d en texto "
              "de overlay, %d con funcion (%d desde AOT)"
              % (main_destinos, main_aot, main_en_texto, main_resueltos,
                 main_aot_resueltos))
    return 0


if __name__ == "__main__":
    sys.exit(main())

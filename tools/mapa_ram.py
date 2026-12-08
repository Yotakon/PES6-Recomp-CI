#!/usr/bin/env python3
"""Mapa de la RAM del guest de PES 6 PSP (ULES00476).

Construye el mapa de los 32 MB de RAM fisica (0x08000000-0x0A000000, de los
que el juego ve 24 MB en 0x08800000-0x0A000000), los 2 MB de EDRAM
(0x04000000) y el scratchpad (0x00010000) a partir de lo que se sabe sin
ejecutar el juego:

  * segmentos PT_LOAD del EBOOT (`--elf`), con filesz/memsz y .bss;
  * los 36 modulos de `over.afs` (`--over-afs`), cada uno con su ventana de
    carga, texto, datos y bss (cabecera MWo3, ver `extraer_overlays.py`);
  * opcionalmente, un log del oraculo o del port (`--log`) para anadir las
    asignaciones de heap, las pilas pedidas por los hilos y los framebuffers
    que el juego uso de verdad.

Ademas de la tabla, comprueba solapes que rompen el juego:

  * un overlay que se sale de la zona reservada de la imagen del EBOOT
    (0x08804000-0x09C0C000) e invade el heap del host;
  * dos modulos de ventanas distintas cuyas bss se pisan;
  * el heap del host (kHeapStart) dentro de una ventana de overlay.

Uso
===

  ./mapa_ram.py                                   # mapa estatico (ELF+over.afs)
  ./mapa_ram.py --log ref.log                     # + heap/hilos/framebuffers
  ./mapa_ram.py --celda 64K                       # mapa ASCII mas fino
  ./mapa_ram.py --json mapa.json --sin-mapa       # datos para otras herramientas
  ./mapa_ram.py --elf otro.ELF --heap 0x09C10000-0x09F00000

Salida: tabla de regiones ordenada por direccion, mapa ASCII (una celda por
`--celda` bytes) y totales. Sale con codigo 1 si encuentra un solape grave.

Los datos derivados del juego (ELF, over.afs) no se suben al repo; el mapa
solo contiene direcciones y tamanos.
"""
import argparse
import json
import os
import re
import struct
import sys

AQUI = os.path.dirname(os.path.abspath(__file__))
RAIZ = os.path.dirname(AQUI)

FISICA_BASE = 0x08000000   # 32 MB de RAM fisica
RAM_BASE = 0x08800000      # particion de usuario (24 MB)
RAM_FIN = 0x0A000000
EDRAM_BASE = 0x04000000
EDRAM_TAM = 0x00200000
SCRATCH_BASE = 0x00010000
SCRATCH_TAM = 0x00004000
# Valores por defecto del host (profiles/pes6/host/hle_core.cpp). Se pueden
# cambiar con --heap si el layout del port cambia.
HEAP_DEFECTO = (0x09C10000, 0x09F00000)

VTALLA = {0: 2, 1: 2, 2: 2, 3: 4}  # 565, 5551, 4444, 8888 -> bytes/pixel
ALTO_PANTALLA = 272

TIPOS = {
    "kernel": ("N", "RAM del kernel (no accesible al juego)"),
    "scratch": ("S", "scratchpad 16 KB"),
    "edram": ("V", "EDRAM (framebuffers, listas GE)"),
    "codigo": ("C", "codigo/texto de la imagen o de un overlay"),
    "datos": ("D", "datos (rodata/data) del EBOOT o de un overlay"),
    "bss": ("B", "bss/reserva sin fichero"),
    "heap": ("H", "heap del host (sceKernelAllocPartitionMemory)"),
    "pila": ("K", "pila de hilo (solo si el log la situa)"),
    "fb": ("F", "framebuffer de sceDisplaySetFrameBuf"),
    "libre": (".", "libre"),
}


def leer_elf(ruta):
    """Segmentos PT_LOAD y .bss del ELF (formato ELF32 little endian)."""
    d = open(ruta, "rb").read()
    if d[:4] != b"\x7fELF":
        raise SystemExit("%s no es un ELF" % ruta)
    if d[4] != 1 or d[5] != 1:
        raise SystemExit("%s no es ELF32 little endian" % ruta)
    entry, phoff, shoff, _, _, phnum, shnum, shstrndx = struct.unpack_from(
        "<IIIIHHHH", d, 0x18)
    segmentos = []
    for i in range(phnum):
        tipo, off, vaddr, paddr, filesz, memsz, flags, align = struct.unpack_from(
            "<IIIIIIII", d, phoff + i * 32)
        if tipo != 1:  # PT_LOAD
            continue
        segmentos.append({
            "vaddr": vaddr, "filesz": filesz, "memsz": memsz,
            "off": off, "rwx": flags, "align": align,
        })
    bss = None
    try:
        shstr = struct.unpack_from("<IIIIIIIIII", d, shoff + shstrndx * 40)
        nombres = d[shstr[4]:shstr[4] + shstr[5]]
        for i in range(shnum):
            s = struct.unpack_from("<IIIIIIIIII", d, shoff + i * 40)
            fin = nombres.find(b"\0", s[0])
            nombre = nombres[s[0]:fin].decode("latin1")
            if nombre == ".bss":
                bss = {"vaddr": s[3], "tam": s[5]}
    except (struct.error, IndexError):
        pass
    return {"entry": entry, "segmentos": segmentos, "bss": bss}


def leer_overlays(ruta):
    """Los 36 modulos de over.afs: ventana de carga, texto, datos y bss."""
    modulos = []
    with open(ruta, "rb") as f:
        toc = f.read(0x24 * 8)
        for i in range(0x24):
            bloque, nbloques = struct.unpack_from("<II", toc, i * 8)
            if bloque == 0 or nbloques == 0:
                continue
            f.seek(bloque * 0x800)
            hdr = f.read(0x80)
            if len(hdr) < 0x80 or hdr[:4] != b"MWo3":
                continue
            load, text, data, bss = struct.unpack_from("<IIII", hdr, 0x08)
            nombre = hdr[0x20:0x60].split(b"\0")[0].decode("latin1")
            if not nombre.endswith(".ovl"):
                continue
            modulos.append({
                "id": struct.unpack_from("<I", hdr, 0x04)[0],
                "nombre": nombre[:-4],
                "load": load, "text": text, "data": data, "bss": bss,
                "off": bloque * 0x800,
            })
    return modulos


def region_de_modulo(m):
    """Layout en RAM: texto en load, datos en load+0x40+text, bss detras."""
    inicio = m["load"]
    fin_texto = inicio + m["text"]
    inicio_datos = fin_texto + 0x40
    fin_datos = inicio_datos + m["data"]
    fin_bss = fin_datos + m["bss"]
    return inicio, fin_texto, inicio_datos, fin_datos, fin_bss


def parsear_log(ruta):
    """Saca del log asignaciones, pilas y framebuffers."""
    re_alloc = re.compile(r"=sceKernelAllocPartitionMemory\(([^)]*)\)")
    re_alloc_host = re.compile(
        r"\[hle\] alloc type=(\d+) (\d+) B -> 0x([0-9A-Fa-f]+)")
    re_hilo = re.compile(r"=sceKernelCreateThread\(([^)]*)\)")
    re_fb = re.compile(r"=sceDisplaySetFrameBuf\(([^)]*)\)")
    allocs, hilos, fbs = [], [], {}
    with open(ruta, "r", encoding="latin1", errors="replace") as f:
        for linea in f:
            if "sceKernelAlloc" not in linea and "sceKernelCreateThread" not in linea \
                    and "sceDisplaySetFrameBuf" not in linea \
                    and "[hle] alloc" not in linea:
                continue
            m = re_alloc.search(linea)
            if m:
                campos = [c.strip() for c in m.group(1).split(",")]
                if len(campos) >= 5:
                    try:
                        tam = int(campos[3], 16)
                        pista = int(campos[4], 16)
                    except ValueError:
                        continue
                    allocs.append({"nombre": campos[1], "tipo": int(campos[2]),
                                   "tam": tam, "pista": pista, "addr": None})
                continue
            m = re_alloc_host.search(linea)
            if m:
                allocs.append({"nombre": "?", "tipo": int(m.group(1)),
                               "tam": int(m.group(2)),
                               "addr": int(m.group(3), 16)})
                continue
            m = re_hilo.search(linea)
            if m:
                campos = [c.strip() for c in m.group(1).split(",")]
                if len(campos) >= 4:
                    try:
                        hilos.append({"nombre": campos[0],
                                      "entrada": int(campos[1], 16),
                                      "prio": int(campos[2], 16),
                                      "pila": int(campos[3], 16)})
                    except ValueError:
                        pass
                continue
            m = re_fb.search(linea)
            if m:
                campos = [c.strip() for c in m.group(1).split(",")]
                if len(campos) >= 3:
                    try:
                        # PPSSPP registra la direccion en hex y el resto en
                        # decimal: sceDisplaySetFrameBuf(04044000, 512, 1, 1).
                        addr = int(campos[0], 16)
                        stride = int(campos[1], 10)
                        fmt = int(campos[2], 10)
                    except ValueError:
                        continue
                    fbs[addr] = (stride, fmt)
    return allocs, hilos, fbs


def regiones(elf, modulos, log, heap):
    out = []

    def add(nombre, tipo, inicio, tam, extra=""):
        if tam > 0:
            out.append({"nombre": nombre, "tipo": tipo, "inicio": inicio,
                        "fin": inicio + tam, "tam": tam, "extra": extra})

    add("RAM kernel", "kernel", FISICA_BASE, RAM_BASE - FISICA_BASE)
    add("scratchpad", "scratch", SCRATCH_BASE, SCRATCH_TAM)
    add("EDRAM", "edram", EDRAM_BASE, EDRAM_TAM)
    add("heap del host", "heap", heap[0], heap[1] - heap[0])

    if elf:
        for i, s in enumerate(elf["segmentos"]):
            if s["vaddr"] < RAM_BASE or s["vaddr"] >= RAM_FIN:
                continue
            if s["filesz"]:
                rwx = "rwx" if s["rwx"] == 7 else (
                    "r-x" if s["rwx"] & 4 else "rw-")
                add("imagen PT_LOAD%d fichero" % i, "codigo", s["vaddr"],
                    s["filesz"], rwx)
            if s["memsz"] > s["filesz"]:
                add("imagen PT_LOAD%d bss" % i, "bss",
                    s["vaddr"] + s["filesz"], s["memsz"] - s["filesz"])
        if elf["bss"] and elf["bss"]["tam"]:
            add(".bss", "bss", elf["bss"]["vaddr"], elf["bss"]["tam"])

    for m in modulos:
        ini, fin_txt, ini_dat, fin_dat, fin_bss = region_de_modulo(m)
        add("%s texto" % m["nombre"], "codigo", ini, m["text"])
        add("%s datos" % m["nombre"], "datos", ini_dat, m["data"])
        if m["bss"]:
            add("%s bss" % m["nombre"], "bss", fin_dat, m["bss"])
        # Los modulos que comparten `load` son alternativas de la misma
        # ventana; el solape solo es grave entre ventanas distintas.
        for r in out:
            if r["nombre"].split()[0] == m["nombre"]:
                r["ventana"] = m["load"]

    if log:
        allocs, _, fbs = parsear_log(log)
        for a in allocs:
            addr = a.get("addr")
            if addr is None:
                # PPSSPP no registra la direccion: se marca como pedida.
                continue
            add("heap %s (uid?)" % a["nombre"], "heap", addr, a["tam"])
        for addr, (stride, fmt) in sorted(fbs.items()):
            tam = stride * ALTO_PANTALLA * VTALLA.get(fmt, 2)
            add("framebuffer 0x%08X" % addr, "fb", addr, tam,
                "stride=%u fmt=%u" % (stride, fmt))
    return out


def solapes(regs, heap):
    """Solapes del layout.

    Una "ventana" es el intervalo que reserva cada modulo. Varios modulos
    comparten `load` a proposito (son alternativas: game/select/lobby...), y
    algunas ventanas se pisan entre si (game con edit/masterleague): el juego
    no las mantiene cargadas a la vez, asi que es un aviso, no un fallo.

    Grave: un overlay que se sale de la zona reservada de la imagen del EBOOT
    (0x08804000-0x09C0C000) o que invade el heap del host.
    """
    graves, avisos = [], []
    ventanas = {}
    for r in regs:
        if "ventana" not in r:
            continue
        v = ventanas.setdefault(r["ventana"], {"min": r["inicio"], "max": r["fin"],
                                               "nombres": set()})
        v["min"] = min(v["min"], r["inicio"])
        v["max"] = max(v["max"], r["fin"])
        v["nombres"].add(r["nombre"].split()[0])
    orden = sorted(ventanas.items())
    for i, (load_a, a) in enumerate(orden):
        for load_b, b in orden[i + 1:]:
            if b["min"] >= a["max"]:
                continue
            avisos.append(("ventana 0x%08X (%s) <-> 0x%08X (%s)" % (
                load_a, ", ".join(sorted(a["nombres"])),
                load_b, ", ".join(sorted(b["nombres"]))),
                "se pisan %s; no pueden coexistir" % formatea(
                    min(a["max"], b["max"]) - b["min"])))
    for load, v in orden:
        nombre = "ventana 0x%08X (%s)" % (load, ", ".join(sorted(v["nombres"])))
        if v["max"] > 0x09C0C000:
            graves.append((nombre, "imagen 0x08804000-0x09C0C000",
                           "se sale %s" % formatea(v["max"] - 0x09C0C000)))
        if v["min"] < RAM_BASE:
            avisos.append((nombre, "empieza antes de la RAM de usuario"))
    for r in regs:
        if r["inicio"] < heap[1] and r["fin"] > heap[0] and "heap" not in r["nombre"]:
            graves.append((r["nombre"], "heap del host 0x%08X-0x%08X" % heap,
                           "invade %s" % formatea(
                               min(r["fin"], heap[1]) - max(r["inicio"], heap[0]))))
    return graves, avisos


def mapa_ascii(regs, base, tam, celda):
    n = (tam + celda - 1) // celda
    celdas = []
    for i in range(n):
        ini = base + i * celda
        fin = ini + celda
        elegido = None
        for r in sorted(regs, key=lambda r: -r["tam"]):
            if r["inicio"] < fin and r["fin"] > ini:
                # Preferir la region mas especifica (menor) para pintar.
                if elegido is None or r["tam"] < elegido["tam"]:
                    elegido = r
        celdas.append(TIPOS.get(elegido["tipo"], ("?", "?"))[0]
                      if elegido else TIPOS["libre"][0])
    return celdas


def formatea(n):
    if n >= 1024 * 1024:
        return "%.2f MB" % (n / 1024.0 / 1024.0)
    if n >= 1024:
        return "%.1f KB" % (n / 1024.0)
    return "%d B" % n


# ---- volcado en vivo del port ([ram]) -----------------------------------
RE_RAM_CAB = re.compile(r"\[ram\] ---- (.*) t=(\d+)ms ----")
RE_RAM_HEAP = re.compile(
    r"\[ram\] heap 0x([0-9A-Fa-f]+)-0x([0-9A-Fa-f]+) usado=(\d+) libre=(\d+) "
    r"bloques=(\d+)")
RE_RAM_BLOQUE = re.compile(
    r"\[ram\]   heap uid=(\d+) '(.*)' tipo=(\d+) base=0x([0-9A-Fa-f]+) "
    r"tam=0x([0-9A-Fa-f]+) fin=0x([0-9A-Fa-f]+)")
RE_RAM_PILAS = re.compile(
    r"\[ram\] pilas 0x([0-9A-Fa-f]+)-0x([0-9A-Fa-f]+) usadas=(\d+) "
    r"hueco_max=(\d+) hilos=(\d+) fallos=(\d+)")
RE_RAM_PILA = re.compile(
    r"\[ram\]   pila uid=(\d+) '(.*)' base=0x([0-9A-Fa-f]+) "
    r"tam=0x([0-9A-Fa-f]+) sp=0x([0-9A-Fa-f]+)")
RE_RAM_OVL_CAB = re.compile(r"\[ram\] overlays montados=(\d+) conocidos=(\d+)")
RE_RAM_OVL = re.compile(
    r"\[ram\]   overlay id=(\d+) (\S+) load=0x([0-9A-Fa-f]+) text=0x([0-9A-Fa-f]+) "
    r"bss=0x([0-9A-Fa-f]+) fin=0x([0-9A-Fa-f]+) (\S+)")
RE_RAM_FB = re.compile(
    r"\[ram\]   fb 0x([0-9A-Fa-f]+) stride=(\d+) fmt=(\d+) tam=(\d+)")
RE_RAM_RSS = re.compile(r"\[ram\] host rss=(\d+)KB")


def leer_vivo(ruta):
    """Ultimo volcado [ram] del log del port."""
    vivo = None
    actual = None
    with open(ruta, "r", encoding="latin1", errors="replace") as f:
        for linea in f:
            if "[ram]" not in linea:
                continue
            m = RE_RAM_CAB.search(linea)
            if m:
                actual = {"motivo": m.group(1), "t_ms": int(m.group(2)),
                          "bloques": [], "pilas": [], "overlays": [], "fbs": [],
                          "rss_kb": 0}
                vivo = actual
                continue
            if actual is None:
                continue
            m = RE_RAM_HEAP.search(linea)
            if m:
                actual["heap"] = {"base": int(m.group(1), 16),
                                  "fin": int(m.group(2), 16),
                                  "usado": int(m.group(3)),
                                  "libre": int(m.group(4)),
                                  "n": int(m.group(5))}
                continue
            m = RE_RAM_BLOQUE.search(linea)
            if m:
                actual["bloques"].append({
                    "uid": int(m.group(1)), "nombre": m.group(2),
                    "tipo": int(m.group(3)), "base": int(m.group(4), 16),
                    "tam": int(m.group(5), 16)})
                continue
            m = RE_RAM_PILAS.search(linea)
            if m:
                actual["pilas_cab"] = {"base": int(m.group(1), 16),
                                       "fin": int(m.group(2), 16),
                                       "usadas": int(m.group(3)),
                                       "hueco_max": int(m.group(4)),
                                       "hilos": int(m.group(5)),
                                       "fallos": int(m.group(6))}
                continue
            m = RE_RAM_PILA.search(linea)
            if m:
                actual["pilas"].append({
                    "uid": int(m.group(1)), "nombre": m.group(2),
                    "base": int(m.group(3), 16), "tam": int(m.group(4), 16),
                    "sp": int(m.group(5), 16)})
                continue
            m = RE_RAM_OVL_CAB.search(linea)
            if m:
                actual["ovl_cab"] = {"montados": int(m.group(1)),
                                     "conocidos": int(m.group(2))}
                continue
            m = RE_RAM_OVL.search(linea)
            if m:
                actual["overlays"].append({
                    "id": int(m.group(1)), "nombre": m.group(2),
                    "load": int(m.group(3), 16), "text": int(m.group(4), 16),
                    "bss": int(m.group(5), 16), "fin": int(m.group(6), 16),
                    "estado": m.group(7)})
                continue
            m = RE_RAM_FB.search(linea)
            if m:
                actual["fbs"].append({"addr": int(m.group(1), 16),
                                      "stride": int(m.group(2)),
                                      "fmt": int(m.group(3)),
                                      "tam": int(m.group(4))})
                continue
            m = RE_RAM_RSS.search(linea)
            if m:
                actual["rss_kb"] = int(m.group(1))
    return vivo


def comparar_vivo(vivo, regs, modulos, referencia):
    """Compara el volcado en vivo con el mapa estatico y el inventario del
    oraculo. Devuelve (problemas, notas)."""
    problemas, notas = [], []
    heap = next((r for r in regs if "heap" in r["nombre"] and r["tipo"] == "heap"), None)
    if heap is None:
        heap = {"inicio": HEAP_DEFECTO[0], "fin": HEAP_DEFECTO[1]}

    # 1) Todo bloque de heap y toda pila, dentro de su zona.
    for b in vivo.get("bloques", []):
        if b["base"] < heap["inicio"] or b["base"] + b["tam"] > heap["fin"]:
            problemas.append(
                "heap '%s' 0x%08X+0x%X fuera de 0x%08X-0x%08X" %
                (b["nombre"], b["base"], b["tam"], heap["inicio"], heap["fin"]))
    cab = vivo.get("pilas_cab")
    if cab:
        for p in vivo.get("pilas", []):
            if p["base"] < cab["base"] or p["base"] + p["tam"] > cab["fin"]:
                problemas.append("pila '%s' 0x%08X+0x%X fuera de 0x%08X-0x%08X" %
                                 (p["nombre"], p["base"], p["tam"],
                                  cab["base"], cab["fin"]))
        ocupado = sum(p["tam"] for p in vivo.get("pilas", []))
        notas.append("pilas: %d hilos, %s de %s (hueco maximo %s, fallos %d)" %
                     (len(vivo.get("pilas", [])), formatea(ocupado),
                      formatea(cab["fin"] - cab["base"]),
                      formatea(cab["hueco_max"]), cab["fallos"]))
        for p in vivo.get("pilas", []):
            if p["sp"] < p["base"] or p["sp"] >= p["base"] + p["tam"]:
                problemas.append("pila '%s' sp=0x%08X fuera del bloque 0x%08X+0x%X" %
                                 (p["nombre"], p["sp"], p["base"], p["tam"]))

    # 2) Overlays: ventana conocida y texto intacto. El id del host es el
    # orden de montaje, no el campo id del fichero: se compara por nombre.
    por_nombre = {m["nombre"]: m for m in modulos}
    for o in vivo.get("overlays", []):
        m = por_nombre.get(o["nombre"])
        if m:
            ini, _, _, _, fin = region_de_modulo(m)
            if (o["load"], o["text"]) != (m["load"], m["text"]):
                problemas.append("overlay '%s' load/text distintos del fichero "
                                 "(0x%08X/0x%X vs 0x%08X/0x%X)" %
                                 (o["nombre"], o["load"], o["text"],
                                  m["load"], m["text"]))
            if o["fin"] > 0x09C0C000:
                problemas.append("overlay '%s' termina en 0x%08X, fuera de la imagen" %
                                 (o["nombre"], o["fin"]))
        if o["estado"] == "CAMBIADO":
            problemas.append("overlay '%s' con el texto CAMBIADO (lo piso algo)" %
                             o["nombre"])

    # 3) Framebuffers: los del oraculo.
    if referencia:
        allocs, hilos, fbs = parsear_log(referencia)
        fbs = {a: v for a, v in fbs.items() if a != 0}
        if fbs:
            faltan = [a for a in fbs if a not in {x["addr"] for x in vivo.get("fbs", [])}]
            if faltan:
                notas.append("framebuffers del oraculo que el port no uso: " +
                             ", ".join("0x%08X" % a for a in sorted(faltan)))
        # 4) Hilos: nombres del oraculo sin instancia viva.
        nombres_vivos = {p["nombre"] for p in vivo.get("pilas", [])}
        for nombre in sorted({h["nombre"] for h in hilos if h["nombre"]}):
            if nombre not in nombres_vivos:
                notas.append("el oraculo creo el hilo '%s' y en este volcado no esta vivo"
                             % nombre)
        # 5) Heap: bloques del oraculo.
        for a in allocs:
            if a["nombre"] == "?":
                continue
            igual = [b for b in vivo.get("bloques", [])
                     if b["nombre"] == a["nombre"]]
            if not igual:
                notas.append("el oraculo pidio heap '%s' (%s) y el port no lo tiene"
                             % (a["nombre"], formatea(a["tam"])))
            elif igual[0]["tam"] < a["tam"]:
                notas.append("heap '%s': el port dio %s y el oraculo %s" %
                             (a["nombre"], formatea(igual[0]["tam"]),
                              formatea(a["tam"])))
    return problemas, notas


def informe_vivo(vivo, regs, modulos, referencia):
    print("Volcado en vivo [ram]")
    print("  motivo=%s t=%dms" % (vivo["motivo"], vivo["t_ms"]))
    if "heap" in vivo:
        h = vivo["heap"]
        print("  heap   0x%08X-0x%08X usado=%s libre=%s bloques=%d" %
              (h["base"], h["fin"], formatea(h["usado"]), formatea(h["libre"]),
               h["n"]))
    if "pilas_cab" in vivo:
        c = vivo["pilas_cab"]
        print("  pilas  0x%08X-0x%08X hilos=%d usadas=%s fallos=%d" %
              (c["base"], c["fin"], len(vivo["pilas"]), formatea(c["usadas"]),
               c["fallos"]))
    if "ovl_cab" in vivo:
        print("  overlays montados=%d conocidos=%d" %
              (vivo["ovl_cab"]["montados"], vivo["ovl_cab"]["conocidos"]))
    print("  framebuffers=%d  rss=%s" %
          (len(vivo["fbs"]), formatea(vivo["rss_kb"] * 1024)))
    problemas, notas = comparar_vivo(vivo, regs, modulos, referencia)
    print("\nComparacion con el mapa normal")
    if not problemas and not notas:
        print("  OK")
    for p in problemas:
        print("  FALLO %s" % p)
    for n in notas:
        print("  NOTA %s" % n)
    return 1 if problemas else 0



def main():
    ap = argparse.ArgumentParser(
        description="Mapa de la RAM del guest de PES 6 (ELF + over.afs + log).")
    ap.add_argument("--elf", default=os.path.join(RAIZ, "assets",
                                                  "pes6_EBOOT.ELF"))
    ap.add_argument("--over-afs", default=os.path.join(RAIZ, "assets",
                                                       "over.afs"))
    ap.add_argument("--log", help="log del oraculo o del port")
    ap.add_argument("--heap", default="0x%08X-0x%08X" % HEAP_DEFECTO,
                    help="heap del host (defecto 0x09C10000-0x09F00000)")
    ap.add_argument("--celda", default="512K",
                    help="tamano de celda del mapa ASCII (512K, 64K, ...)")
    ap.add_argument("--sin-mapa", action="store_true")
    ap.add_argument("--json", help="escribe el mapa en JSON")
    ap.add_argument("--vivo", metavar="LOG",
                    help="compara el ultimo volcado [ram] del log del port")
    ap.add_argument("--referencia", metavar="LOG",
                    help="log del oraculo para el inventario (defecto: el de "
                         "build/evidencia/partido_ref/ref.log si existe)")
    ap.add_argument("--todo", action="store_true",
                    help="incluye regiones de 0 bytes y detalle por modulo")
    args = ap.parse_args()

    heap = tuple(int(x, 16) for x in args.heap.split("-"))
    elf = leer_elf(args.elf) if os.path.exists(args.elf) else None
    modulos = leer_overlays(args.over_afs) if os.path.exists(args.over_afs) else []
    if not elf and not modulos:
        raise SystemExit("faltan --elf y --over-afs (assets no esta en el repo)")
    regs = regiones(elf, modulos, args.log, heap)

    if args.vivo:
        vivo = leer_vivo(args.vivo)
        if vivo is None:
            raise SystemExit("no hay lineas [ram] en %s" % args.vivo)
        referencia = args.referencia
        if referencia is None:
            por_defecto = os.path.join(RAIZ, "build/evidencia/partido_ref/ref.log")
            if os.path.exists(por_defecto):
                referencia = por_defecto
        return informe_vivo(vivo, regs, modulos, referencia)

    print("Recursos del guest (PES 6 PSP, ULES00476)")
    print("  RAM fisica 0x%08X-0x%08X  %s (kernel %s + usuario %s)"
          % (FISICA_BASE, RAM_FIN, formatea(RAM_FIN - FISICA_BASE),
             formatea(RAM_BASE - FISICA_BASE), formatea(RAM_FIN - RAM_BASE)))
    print("  EDRAM 0x%08X-0x%08X  %s" % (EDRAM_BASE, EDRAM_BASE + EDRAM_TAM,
                                         formatea(EDRAM_TAM)))
    print("  heap  0x%08X-0x%08X  %s" % (heap[0], heap[1], formatea(heap[1] - heap[0])))
    if elf:
        print("  EBOOT entry=0x%08X  %d segmentos PT_LOAD"
              % (elf["entry"], len(elf["segmentos"])))
    print("  overlays: %d modulos en %d ventanas"
          % (len(modulos), len({m["load"] for m in modulos})))

    # Uso agrupado: imagen, overlays por ventana, heap, framebuffers.
    agrupado = {}
    for r in regs:
        clave = r["nombre"].split()[0] if " " in r["nombre"] else r["nombre"]
        base, tam_ = r["inicio"], r["tam"]
        if clave not in agrupado:
            agrupado[clave] = {"min": base, "max": base + tam_, "tipos": set()}
        agrupado[clave]["min"] = min(agrupado[clave]["min"], base)
        agrupado[clave]["max"] = max(agrupado[clave]["max"], base + tam_)
        agrupado[clave]["tipos"].add(r["tipo"])

    print("\nRegiones (agrupadas por dueno)")
    print("  %-28s %-11s %-11s %-10s" % ("dueno", "inicio", "fin", "tamano"))
    for nombre, d in sorted(agrupado.items(), key=lambda kv: kv[1]["min"]):
        print("  %-28s 0x%08X  0x%08X  %-10s" %
              (nombre, d["min"], d["max"], formatea(d["max"] - d["min"])))

    if modulos:
        print("\nVentanas de carga de overlays (modulos que comparten load)")
        print("  %-10s %-11s %-10s %-9s %s" %
              ("load", "fin", "usado", "hueco", "modulos"))
        ventanas = {}
        for m in modulos:
            ini, _, _, _, fin = region_de_modulo(m)
            v = ventanas.setdefault(m["load"], {"fin": fin, "nombres": []})
            v["fin"] = max(v["fin"], fin)
            v["nombres"].append(m["nombre"])
        orden = sorted(ventanas.items())
        for i, (load, v) in enumerate(orden):
            siguiente = orden[i + 1][0] if i + 1 < len(orden) else 0x0A000000
            hueco = siguiente - v["fin"]
            texto_hueco = (formatea(hueco) if hueco >= 0
                           else "solapa " + formatea(-hueco))
            print("  0x%08X 0x%08X %-10s %-13s %s" %
                  (load, v["fin"], formatea(v["fin"] - load),
                   texto_hueco, ", ".join(sorted(v["nombres"]))))

    if args.todo:
        print("\nDetalle por region")
        for r in sorted(regs, key=lambda r: r["inicio"]):
            print("  %-11s 0x%08X-0x%08X %-9s %s %s" %
                  (TIPOS.get(r["tipo"], ("?",))[0], r["inicio"], r["fin"],
                   formatea(r["tam"]), r["nombre"], r["extra"]))

    graves, avisos = solapes(regs, heap)
    print("\nComprobaciones")
    if not graves and not avisos:
        print("  OK: sin solapes")
    for a, b, detalle in graves:
        print("  FALLO %s <-> %s: %s" % (a, b, detalle))
    for a, b in avisos:
        print("  AVISO %s: %s" % (a, b))

    if not args.sin_mapa:
        celda = parsear_tamano(args.celda)
        print("\nMapa de RAM fisica (una celda = %s)" % formatea(celda))
        celdas = mapa_ascii(regs, FISICA_BASE, RAM_FIN - FISICA_BASE, celda)
        ancho = 64
        for i in range(0, len(celdas), ancho):
            ini = FISICA_BASE + i * celda
            print("  0x%08X |%s|" % (ini, "".join(celdas[i:i + ancho])))
        leyenda = " ".join("%s=%s" % (v[0], v[1]) for v in TIPOS.values())
        print("  " + leyenda)

    if args.json:
        with open(args.json, "w") as f:
            json.dump({"ram": [RAM_BASE, RAM_FIN],
                       "edram": [EDRAM_BASE, EDRAM_TAM],
                       "heap": list(heap), "regiones": regs}, f, indent=1)
        print("\nJSON: %s" % args.json)

    return 1 if graves else 0


def parsear_tamano(texto):
    t = texto.strip().upper()
    if t.endswith("K"):
        return int(t[:-1], 0) * 1024
    if t.endswith("M"):
        return int(t[:-1], 0) * 1024 * 1024
    return int(t, 0)


if __name__ == "__main__":
    sys.exit(main())

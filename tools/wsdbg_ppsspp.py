#!/usr/bin/env python3
"""Cliente del depurador WebSocket de PPSSPP (sin dependencias).

Origen: pes2011-ramdump/tools/probar/wsdbg_ppsspp.py (PES-PSP). Se usa igual
para PES 6 y anade `ge-ctx`, que vuelca el contexto del GE del juego.

PPSSPP expone un depurador JSON/WebSocket con `--debugger` o `--debugger-run`
(documentado en docs/WebSocketDebugger.md del repositorio de PPSSPP). Esta
herramienta se conecta, pide memoria y la lee/escribe/busca, o traza accesos
con un breakpoint de memoria.

Uso:
  wsdbg_ppsspp.py PORT info
  wsdbg_ppsspp.py PORT read 0x08804000 64 [--out RAM.bin]
  wsdbg_ppsspp.py PORT read32 0x08B49558 4
  wsdbg_ppsspp.py PORT write 0x08F42B0C 2A01009A
  wsdbg_ppsspp.py PORT search 0x08800000 0x02000000 4E4F525448 [--align 1]
  wsdbg_ppsspp.py PORT trace 0x08B49240 0x08B49600 --write --seconds 60
  wsdbg_ppsspp.py PORT ge-ctx [--watch 60]
  wsdbg_ppsspp.py PORT screenshot --out FOTO.png [--raw FOTO.bin]
  wsdbg_ppsspp.py PORT ge-lists DIR

`ge-ctx` lee el contexto grafico de PES 6 en 0x08AA2E5C (base, +0x0C indice,
+0x48 buffer actual, 4 entradas de 252 B en +0x4C con enlace en +0xF8) y, con
--watch, solo imprime cuando cambia. Sirve de oraculo contra el runtime propio.

Notas:
  - Los breakpoints de memoria solo funcionan con `--cpu=interpreter`; con JIT
    PPSSPP no los comprueba (MIPSTables.cpp, "interpret").
  - Con el interprete hay que lanzar el emulador con `--memread=ignore
    --memwrite=ignore` para que no se pare en cada acceso no mapeado.
  - Para el ISO de PES 2011 el titulo "PULSA UN BOTON" sale hacia los 58-60 s
    emulados; CROSS cada 2 s desde 58 s llega al menu.

Probado contra PPSSPPHeadless b912959 (android-aarch64) con
/sdcard/Download/ULUS10553_liga.iso.
"""
import argparse
import base64
import json
import os
import socket
import struct
import sys
import time


class WS:
    """WebSocket minimo (cliente) para el endpoint /debugger."""

    def __init__(self, port, host="127.0.0.1", timeout=10.0):
        self.sock = socket.create_connection((host, port), timeout=timeout)
        key = base64.b64encode(os.urandom(16)).decode()
        req = (
            "GET /debugger HTTP/1.1\r\n"
            f"Host: {host}:{port}\r\n"
            "Upgrade: websocket\r\n"
            "Connection: Upgrade\r\n"
            f"Sec-WebSocket-Key: {key}\r\n"
            "Sec-WebSocket-Version: 13\r\n"
            "\r\n"
        )
        self.sock.sendall(req.encode())
        buf = b""
        while b"\r\n\r\n" not in buf:
            chunk = self.sock.recv(4096)
            if not chunk:
                raise RuntimeError("handshake cerrado")
            buf += chunk
        head, _, rest = buf.partition(b"\r\n\r\n")
        if b"101" not in head.split(b"\r\n")[0]:
            raise RuntimeError("handshake fallido: %r" % head[:200])
        self.buf = rest
        self.closed = False

    def _read_exact(self, n, timeout):
        end = time.time() + timeout
        while len(self.buf) < n:
            left = end - time.time()
            if left <= 0:
                raise TimeoutError
            self.sock.settimeout(left)
            chunk = self.sock.recv(65536)
            if not chunk:
                self.closed = True
                raise ConnectionError("cerrado")
            self.buf += chunk
        data, self.buf = self.buf[:n], self.buf[n:]
        return data

    def _frame(self, opcode, payload=b""):
        b1 = 0x80 | opcode
        n = len(payload)
        if n < 126:
            hdr = struct.pack("!BB", b1, 0x80 | n)
        elif n < 65536:
            hdr = struct.pack("!BBH", b1, 0x80 | 126, n)
        else:
            hdr = struct.pack("!BBQ", b1, 0x80 | 127, n)
        mask = os.urandom(4)
        masked = bytes(c ^ mask[i % 4] for i, c in enumerate(payload))
        return hdr + mask + masked

    def send(self, obj):
        self.sock.sendall(self._frame(1, json.dumps(obj).encode()))

    def recv(self, timeout=5.0):
        """Devuelve el siguiente mensaje JSON o None si expira.

        PPSSPP trocea las respuestas grandes (memory.read) en varios frames:
        hay que acumular los de continuacion (opcode 0) hasta FIN.
        """
        end = time.time() + timeout
        frag = b""
        frag_op = None
        while True:
            left = end - time.time()
            if left <= 0:
                return None
            try:
                hdr = self._read_exact(2, left)
            except TimeoutError:
                return None
            b1, b2 = hdr
            fin = bool(b1 & 0x80)
            opcode = b1 & 0x0F
            n = b2 & 0x7F
            if n == 126:
                n = struct.unpack("!H", self._read_exact(2, left))[0]
            elif n == 127:
                n = struct.unpack("!Q", self._read_exact(8, left))[0]
            mask = self._read_exact(4, left) if b2 & 0x80 else None
            payload = self._read_exact(n, left) if n else b""
            if mask:
                payload = bytes(c ^ mask[i % 4] for i, c in enumerate(payload))
            if opcode == 9:  # ping
                self.sock.sendall(self._frame(10, payload))
                continue
            if opcode == 8:
                self.closed = True
                return None
            if opcode in (1, 2):
                frag, frag_op = payload, opcode
                if not fin:
                    continue
            elif opcode == 0:
                frag += payload
                if not fin:
                    continue
                opcode = frag_op
            else:
                continue
            if opcode in (1, 2):
                text = frag.decode("utf-8", "replace")
                frag = b""
                frag_op = None
                try:
                    return json.loads(text)
                except json.JSONDecodeError:
                    return {"event": "_raw", "text": text}

    def close(self):
        try:
            self.sock.sendall(self._frame(8, b""))
        except OSError:
            pass
        self.sock.close()


def parse_int(s):
    return int(s, 0)


def cmd_info(ws, args):
    ws.send({"event": "version", "name": "wsdbg_ppsspp", "version": "1.0", "ticket": 1})
    ws.send({"event": "cpu.status", "ticket": 2})
    got = {}
    end = time.time() + 5
    while time.time() < end and len(got) < 2:
        m = ws.recv(timeout=1)
        if not m:
            continue
        if m.get("event") == "version":
            print("PPSSPP", m.get("version"), "pid", m.get("pid"))
            print("ISO   ", m.get("path"))
            got["v"] = m
        elif m.get("event") == "cpu.status":
            print("stepping", m.get("stepping"), "pc", hex(m.get("pc", 0)),
                  "ticks", m.get("ticks"), "us", m.get("us"))
            got["c"] = m


def cmd_read(ws, args):
    ws.send({"event": "memory.read", "address": args.addr, "size": args.size, "ticket": 1})
    m = wait_event(ws, "memory.read")
    raw = base64.b64decode(m.get("base64", ""))
    if args.out:
        open(args.out, "wb").write(raw)
        print(f"{len(raw)} bytes -> {args.out}")
        return
    for i in range(0, len(raw), 16):
        chunk = raw[i:i + 16]
        print(f"{args.addr + i:08X}  {chunk.hex(' '):<47}  "
              + "".join(chr(c) if 32 <= c < 127 else "." for c in chunk))


def cmd_read32(ws, args):
    ws.send({"event": "memory.read", "address": args.addr,
             "size": 4 * args.count, "ticket": 1})
    m = wait_event(ws, "memory.read")
    raw = base64.b64decode(m.get("base64", ""))
    for i in range(0, len(raw), 4):
        v = struct.unpack_from("<I", raw, i)[0]
        print(f"{args.addr + i:08X}  {v:08X}  {v}")


def cmd_write(ws, args):
    data = bytes.fromhex(args.hex.replace(" ", ""))
    ws.send({"event": "memory.write", "address": args.addr,
             "base64": base64.b64encode(data).decode(), "ticket": 1})
    m = ws.recv(timeout=5) or {}
    print(json.dumps(m))


def cmd_search(ws, args):
    pat = bytes.fromhex(args.pattern.replace(" ", ""))
    msg = {"event": "memory.search", "address": args.addr, "size": args.size,
           "type": "bytes", "base64": base64.b64encode(pat).decode(),
           "maxResults": args.max, "ticket": 1}
    if args.align:
        msg["align"] = args.align
    ws.send(msg)
    m = wait_event(ws, "memory.search")
    for a in m.get("matches", []):
        print(f"{a:08X}")
    print(f"# {len(m.get('matches', []))} coincidencias"
          + (" (truncado)" if m.get("truncated") else ""))


def cmd_trace(ws, args):
    msg = {"event": "memory.breakpoint.add", "address": args.lo,
           "size": args.hi - args.lo, "enabled": True, "log": True,
           "read": args.read, "write": args.write, "change": False, "ticket": 1}
    ws.send(msg)
    ws.send({"event": "cpu.resume"})
    end = time.time() + args.seconds
    n = 0
    while time.time() < end:
        m = ws.recv(timeout=1)
        if not m:
            continue
        ev = m.get("event")
        if ev == "cpu.breakpoint.hit":
            h = m.get("hit", {})
            n += 1
            print(json.dumps({"pc": hex(h.get("pc", 0)),
                              "addr": hex(h.get("address", 0)),
                              "write": h.get("write"),
                              "size": h.get("size")}))
            ws.send({"event": "cpu.resume"})
        elif ev == "cpu.stepping":
            ws.send({"event": "cpu.resume"})
        elif ev == "error":
            print(json.dumps(m))
    print("# impactos", n)


GE_BASE = 0x08AA2E5C
GE_SPAN = 0x460
GE_ENTRIES = 4
GE_ENTRY_SIZE = 0xFC
GE_ENTRY_LINK = 0xF8


def read_bytes(ws, addr, size):
    ws.send({"event": "memory.read", "address": addr, "size": size, "ticket": 1})
    m = wait_event(ws, "memory.read")
    return base64.b64decode(m.get("base64", ""))


def ge_snapshot(raw):
    u32 = lambda off: struct.unpack_from("<I", raw, off)[0]
    entries = []
    for k in range(GE_ENTRIES):
        base = 0x4C + k * GE_ENTRY_SIZE
        entries.append((k, u32(base), u32(base + 4), u32(base + 8),
                        u32(base + GE_ENTRY_LINK)))
    return {"flag": u32(0x00), "top": u32(0x0C), "buffer": u32(0x48),
            "entries": entries}


def cmd_ge_ctx(ws, args):
    def show(snap):
        print("flag=%u top=%d buffer=0x%08X" % (snap["flag"],
              struct.unpack("<i", struct.pack("<I", snap["top"]))[0],
              snap["buffer"]))
        for k, w0, w4, w8, link in snap["entries"]:
            print("  slot %d: +0=0x%08X +4=0x%08X +8=0x%08X link=%d"
                  % (k, w0, w4, w8,
                     struct.unpack("<i", struct.pack("<I", link))[0]))
    snap = ge_snapshot(read_bytes(ws, GE_BASE, GE_SPAN))
    show(snap)
    if not args.watch:
        return
    end = time.time() + args.watch
    last = (snap["flag"], snap["top"], snap["buffer"],
            tuple(e[4] for e in snap["entries"]))
    while time.time() < end:
        time.sleep(0.2)
        snap = ge_snapshot(read_bytes(ws, GE_BASE, GE_SPAN))
        cur = (snap["flag"], snap["top"], snap["buffer"],
               tuple(e[4] for e in snap["entries"]))
        if cur != last:
            last = cur
            print("-- cambio")
            show(snap)


def pause_for_gpu(ws):
    """El depurador solo entrega buffers de GPU con la CPU detenida."""
    ws.send({"event": "cpu.stepInto", "ticket": 900})
    end = time.time() + 8
    while time.time() < end:
        m = ws.recv(timeout=1)
        if not m:
            continue
        if m.get("event") in ("cpu.stepping", "error"):
            return m
    return None


def resume_cpu(ws):
    ws.send({"event": "cpu.resume"})


def decode_frame(raw, fmt, width, height):
    """Devuelve RGBA8888 a partir del buffer del depurador.

    PPSSPP entrega 2 bytes por pixel cuando el formato de origen es de 16 bits
    (A1B5G5R5, A4B4G4R4, R5G6B5) y 4 cuando es de 32.
    """
    count = width * height
    if count == 0:
        return raw
    bpp = len(raw) // count
    if bpp == 4 and "8888" in (fmt or ""):
        return raw
    fmt16 = bpp == 2
    out = bytearray(count * 4)
    for i in range(count):
        if fmt16:
            v = struct.unpack_from("<H", raw, i * 2)[0]
        else:
            v = struct.unpack_from("<I", raw, i * 4)[0] & 0xFFFF
        r = (v & 0x1F) * 255 // 31
        g = ((v >> 5) & 0x1F) * 255 // 31
        b = ((v >> 10) & 0x1F) * 255 // 31
        out[i * 4:i * 4 + 4] = bytes((r, g, b, 255))
    return bytes(out)


def cmd_screenshot(ws, args):
    pause_for_gpu(ws)
    ws.send({"event": "gpu.buffer.renderColor", "type": "base64", "ticket": 901})
    end = time.time() + 20
    msg = None
    while time.time() < end:
        m = ws.recv(timeout=1)
        if not m:
            continue
        if m.get("event") in ("gpu.buffer.renderColor", "error"):
            msg = m
            break
    resume_cpu(ws)
    if msg is None or msg.get("event") == "error":
        raise SystemExit("sin buffer de GPU: %s" % (msg or {}).get("message"))
    raw = base64.b64decode(msg.get("base64", ""))
    width, height = msg.get("width", 0), msg.get("height", 0)
    fmt = msg.get("format", "")
    pixels = decode_frame(raw, fmt, width, height)
    nonzero = sum(1 for b in pixels[::509] if b)
    print("%dx%d %s bytes=%d no-cero~%d" % (width, height, fmt, len(raw), nonzero))
    for path in (args.raw, args.out):
        if path:
            os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    if args.raw:
        open(args.raw, "wb").write(raw)
        print("raw ->", args.raw)
    if args.out:
        try:
            from PIL import Image
            img = Image.frombytes("RGBA", (width, height), pixels)
            if msg.get("flipped"):
                img = img.transpose(Image.FLIP_TOP_BOTTOM)
            img.save(args.out)
            print("png ->", args.out)
        except ImportError:
            raise SystemExit("falta Pillow: pip install pillow (o usa --raw)")


GE_LIST_ADDRS = (0x089AD3F8, 0x089D78C0)  # listas vistas en el boot de PES 6


def ge_list_length(raw):
    """Corta en el terminador 0x0C000000/0x0D000000."""
    for i in range(0, len(raw) - 3, 4):
        w = struct.unpack_from("<I", raw, i)[0]
        if w in (0x0C000000, 0x0D000000):
            return i + 4
    return len(raw)


def cmd_ge_lists(ws, args):
    os.makedirs(args.dir, exist_ok=True)
    snap = ge_snapshot(read_bytes(ws, GE_BASE, GE_SPAN))
    print("ctx: flag=%u top=%d buffer=0x%08X" % (snap["flag"],
          struct.unpack("<i", struct.pack("<I", snap["top"]))[0], snap["buffer"]))
    addrs = list(GE_LIST_ADDRS)
    if snap["buffer"]:
        addrs.append(snap["buffer"])
    for k, w0, w4, w8, link in snap["entries"]:
        addrs.append(GE_BASE + 0x4C + k * GE_ENTRY_SIZE)
    queue = [(a, 0) for a in addrs]
    seen = set()
    dumped = 0
    while queue and dumped < (64 if args.follow else len(addrs)):
        addr, depth = queue.pop(0)
        if addr in seen or addr == 0 or addr < 0x08800000 or addr >= 0x0A000000:
            continue
        seen.add(addr)
        raw_all = read_bytes(ws, addr, 0x1000)
        raw = raw_all[:ge_list_length(raw_all)]
        if len(raw) < 8:
            continue
        path = os.path.join(args.dir, "oracle_%08X.bin" % addr)
        open(path, "wb").write(raw)
        dumped += 1
        words = [struct.unpack_from("<I", raw, i)[0] for i in range(0, len(raw), 4)]
        nz = sum(1 for w in words if w)
        print("  %s  %d palabras (%d no cero)  primeras: %s"
              % (path, len(words), nz,
                 " ".join("%08X" % w for w in words[:6])))
        if args.follow and depth < 3:
            # Solo saltos de la propia lista (comando 0x10-0x1F seguido de un
            # puntero), no cualquier palabra que parezca direccion: los datos
            # del juego estan llenos de punteros a cadenas y estructuras.
            for i in range(len(words) - 1):
                if not (0x10 <= (words[i] >> 24) <= 0x1F):
                    continue
                target = words[i + 1]
                if 0x08800000 <= target < 0x0A000000 and (target & 3) == 0 \
                        and target not in seen:
                    queue.append((target, depth + 1))


def wait_event(ws, name):
    end = time.time() + 10
    while time.time() < end:
        m = ws.recv(timeout=1)
        if not m:
            continue
        if m.get("event") == name:
            return m
    raise SystemExit(f"sin respuesta a {name}")


def main():
    ap = argparse.ArgumentParser(
        description="Depurador WebSocket de PPSSPP para PES 2011 PSP",
        formatter_class=argparse.RawDescriptionHelpFormatter, epilog=__doc__)
    ap.add_argument("port", type=int, help="puerto de --debugger/--debugger-run")
    sub = ap.add_subparsers(dest="cmd", required=True)

    sub.add_parser("info", help="version de PPSSPP, ISO y estado de la CPU")

    p = sub.add_parser("read", help="volcar memoria")
    p.add_argument("addr", type=parse_int)
    p.add_argument("size", type=parse_int)
    p.add_argument("--out", help="guardar el volcado en un archivo")

    p = sub.add_parser("read32", help="leer palabras u32")
    p.add_argument("addr", type=parse_int)
    p.add_argument("count", type=parse_int, nargs="?", default=1)

    p = sub.add_parser("write", help="escribir bytes (hex)")
    p.add_argument("addr", type=parse_int)
    p.add_argument("hex")

    p = sub.add_parser("search", help="buscar un patron de bytes")
    p.add_argument("addr", type=parse_int)
    p.add_argument("size", type=parse_int)
    p.add_argument("pattern", help="bytes en hexadecimal, p.ej. 4E4F525448")
    p.add_argument("--align", type=int, default=0)
    p.add_argument("--max", type=int, default=64)

    p = sub.add_parser("screenshot", help="guardar el framebuffer del GE (pausa la CPU)")
    p.add_argument("--out", help="PNG de salida")
    p.add_argument("--raw", help="volcado crudo del buffer")

    p = sub.add_parser("ge-lists", help="volcar las listas del GE a DIR")
    p.add_argument("dir", help="directorio de salida")
    p.add_argument("--follow", action="store_true",
                   help="seguir punteros a RAM (sublistas CALL), hasta 64 ficheros")

    p = sub.add_parser("ge-ctx", help="volcar el contexto del GE de PES 6")
    p.add_argument("--watch", type=float, default=0,
                   help="segundos vigilando cambios (0 = una sola lectura)")

    p = sub.add_parser("trace", help="trazar accesos con breakpoint de memoria")
    p.add_argument("lo", type=parse_int)
    p.add_argument("hi", type=parse_int)
    p.add_argument("--read", action="store_true")
    p.add_argument("--write", action="store_true")
    p.add_argument("--seconds", type=float, default=30)

    args = ap.parse_args()
    ws = WS(args.port)
    try:
        {"info": cmd_info, "read": cmd_read, "read32": cmd_read32,
         "write": cmd_write, "search": cmd_search, "trace": cmd_trace,
         "ge-ctx": cmd_ge_ctx, "screenshot": cmd_screenshot,
         "ge-lists": cmd_ge_lists}[args.cmd](ws, args)
    finally:
        ws.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())

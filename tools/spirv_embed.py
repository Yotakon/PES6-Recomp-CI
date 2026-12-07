#!/usr/bin/env python3
"""Embebe ficheros SPIR-V en una cabecera C++ (uint32_t[]).

Uso:
  spirv_embed.py SALIDA.hpp NOMBRE=fichero.spv [...]

Genera `namespace shaders { inline constexpr uint32_t kNembSpv[] = {...}; inline
constexpr size_t kNembSpvWords = ...; }` por cada entrada. Se usa desde CMake
para que el backend no dependa de leer .spv en tiempo de ejecucion.
"""
import os
import struct
import sys


def emit(fh, name, data):
    if len(data) % 4 != 0:
        raise SystemExit("SPIR-V no alineado: %s (%d bytes)" % (name, len(data)))
    words = struct.unpack("<%dI" % (len(data) // 4), data)
    fh.write("inline constexpr unsigned int %sSpv[] = {\n" % name)
    for i in range(0, len(words), 8):
        fh.write("    " + ", ".join("0x%08Xu" % w for w in words[i:i + 8]) + ",\n")
    fh.write("};\n")
    fh.write("inline constexpr unsigned long %sSpvWords = %dul;\n\n"
             % (name, len(words)))


def main(argv):
    if len(argv) < 3:
        print(__doc__.strip().splitlines()[-1], file=sys.stderr)
        return 2
    out, specs = argv[1], argv[2:]
    os.makedirs(os.path.dirname(os.path.abspath(out)), exist_ok=True)
    with open(out, "w") as fh:
        fh.write("// Generado por tools/spirv_embed.py; no editar.\n")
        fh.write("#pragma once\n\n")
        fh.write("namespace shaders {\n\n")
        for spec in specs:
            name, path = spec.split("=", 1)
            with open(path, "rb") as f:
                emit(fh, name, f.read())
        fh.write("}  // namespace shaders\n")
    print("generado %s (%d shaders)" % (out, len(specs)))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))

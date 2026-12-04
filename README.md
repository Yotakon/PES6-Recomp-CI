# PES6-Recomp

Recompilación estática propia de **Pro Evolution Soccer 6 (PSP, PAL `ULES00476`)** a
C++ nativo, con Android ARM64 como objetivo principal. Sin emulador ni JIT: el
código MIPS Allegrex del `EBOOT.BIN` y sus 37 overlays se traduce a C++ y se
compila para el host.

El repositorio **no contiene código ni datos del juego**. El ELF descifrado, los
overlays y los `0_text.afs`/`0_sound.afs` se leen de tu propia copia y quedan en
`assets/` (ignorado por git).

## Estado

Fase 1: binario cargado y mapeado. `EBOOT.BIN` descifrado, `.text` (1,66 MB) con
**6.369 funciones** descubiertas (73,7% de los bytes) y cargador C++ que monta la
imagen en sus direcciones reales. Imports: 28 módulos / 229 NID.

## Herramientas

```sh
# Descifra el EBOOT.BIN y muestra el resumen (compila pspdecrypt la primera vez)
tools/descifrar_eboot.sh EBOOT.BIN assets/pes6_eboot.elf

# Inspección
tools/elf_info.py assets/pes6_eboot.elf
tools/elf_info.py assets/pes6_eboot.elf --imports
tools/elf_info.py assets/pes6_eboot.elf --overlays
tools/elf_info.py assets/pes6_eboot.elf --json

# Mapa de funciones
tools/funciones.py assets/pes6_eboot.elf -o build/pes6/functions.json
tools/funciones.py assets/pes6_eboot.elf --stats

# Cargador
cmake -S . -B build/host -DCMAKE_BUILD_TYPE=Release && cmake --build build/host -j2
build/host/loader_test assets/pes6_eboot.elf
```

## Plan

Ver [docs/ARQUITECTURA.md](docs/ARQUITECTURA.md) y los datos medidos en
[docs/HALLAZGOS.md](docs/HALLAZGOS.md).

## Licencia

MIT para el código propio. `tools/descifrar_eboot.sh` compila
[pspdecrypt](https://github.com/John-K/pspdecrypt) como herramienta externa; no
se distribuye su código ni binario en este repositorio.

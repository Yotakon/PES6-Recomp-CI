# PES6-Recomp

Recompilación estática propia de **Pro Evolution Soccer 6 (PSP, PAL `ULES00476`)** a
C++ nativo, con Android ARM64 como objetivo principal. Sin emulador ni JIT: el
código MIPS Allegrex del `EBOOT.BIN` y sus 37 overlays se traduce a C++ y se
compila para el host.

El repositorio **no contiene código ni datos del juego**. El ELF descifrado, los
overlays y los `0_text.afs`/`0_sound.afs` se leen de tu propia copia y quedan en
`assets/` (ignorado por git).

## Estado

Fase 0: análisis del binario. `EBOOT.BIN` descifrado y verificado; secciones,
overlays con su dirección de carga e imports (28 módulos / 229 NID) extraídos con
`tools/elf_info.py`.

## Herramientas

```sh
# Descifra el EBOOT.BIN y muestra el resumen (compila pspdecrypt la primera vez)
tools/descifrar_eboot.sh EBOOT.BIN assets/pes6_eboot.elf

# Inspección
tools/elf_info.py assets/pes6_eboot.elf
tools/elf_info.py assets/pes6_eboot.elf --imports
tools/elf_info.py assets/pes6_eboot.elf --overlays
tools/elf_info.py assets/pes6_eboot.elf --json
```

## Plan

Ver [docs/ARQUITECTURA.md](docs/ARQUITECTURA.md) y los datos medidos en
[docs/HALLAZGOS.md](docs/HALLAZGOS.md).

## Licencia

MIT para el código propio. `tools/descifrar_eboot.sh` compila
[pspdecrypt](https://github.com/John-K/pspdecrypt) como herramienta externa; no
se distribuye su código ni binario en este repositorio.

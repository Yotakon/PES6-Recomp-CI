# PES6-Recomp

> **Recompilación estática de PES 6 (PSP) para Android ARM64 (`arm64-v8a`).**
> Este proyecto es un *recomp* para Android: traduce el código MIPS Allegrex del
> juego a C++ nativo y lo compila con el NDK para el teléfono. No es un
> emulador, no usa JIT y no apunta a PC, iOS ni a otras plataformas.

Recompilación estática propia de **Pro Evolution Soccer 6 (PSP, PAL `ULES00476`)** a
C++ nativo, con Android ARM64 como objetivo principal. Sin emulador ni JIT: el
código MIPS Allegrex del `EBOOT.BIN` y sus 37 overlays se traduce a C++ y se
compila para el host.

## Plataforma

**Destino único: Android ARM64 (`arm64-v8a`)**, Android 10+ con Vulkan 1.1.
Todo el trabajo de host (SDL3, Vulkan, audio, input) se hace contra ese destino.

Los binarios de consola que se compilan con el compilador del sistema (por
ejemplo `pes6_native` en GitHub Actions, x86_64) son **solo una prueba de
compilación/enlace del corpus**: no son el entregable ni se ejecutan en el
telefono. Un ejecutable para el telefono exige NDK `aarch64-linux-android` y la
capa host Android.

El repositorio **no contiene código ni datos del juego**. El ELF descifrado, los
overlays y los `0_text.afs`/`0_sound.afs` se leen de tu propia copia y quedan en
`assets/` (ignorado por git).

## Estado

Fase 0-1 completas: `EBOOT.BIN` descifrado, `.text` (1.657.356 B) mapeado en sus
direcciones reales, **6.369 funciones** heurísticas y cargador C++ funcional.
Fase 2 en curso: **4.420 funciones** AOT (261.795 instrucciones, 63,2 % de
`.text`), 15 lotes y 40 MB de C++; el binario enlaza y ejecuta el entry hasta la
primera import (`sceKernelSetCompiledSdkVersion`). Faltan tablas de salto, el AOT
de los overlays (los 36 `MWo3` ya están extraídos y analizados en `analysis/ovl`)
y la capa de plataforma (229 imports, GE, audio, vídeo). Estado medido y
plan en [docs/ESTADO.md](docs/ESTADO.md).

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

# Overlays de over.afs (MWo3): extrae los 37, genera ELF por modulo y analiza
tools/extraer_overlays.py --afs assets/pes6_over.afs -o analysis/ovl
tools/extraer_overlays.py --afs assets/pes6_over.afs --listar

# Corpus AOT: psp_analyze da instrucciones, psp_recomp espera bytes
tools/preparar_csv_aot.py profiles/pes6/analysis/pes6_functions_aot.csv build/funciones_size.csv
tools/limpiar_unidad_aot.py profiles/pes6/generated/part_0000.cpp --check

# Prólogos que no cubre psp_analyze: tablas de salto, punteros e inmediatos
tools/tablas_salto.py assets/pes6_eboot.elf \
    --known profiles/pes6/analysis/pes6_functions_aot.csv \
    --out profiles/pes6/analysis/pes6_prologos_hueco.csv \
    --verified profiles/pes6/analysis/pes6_prologos_verificados.csv

# Nombres de NID desde los stubs de pspsdk (para el HLE)
tools/nids_pspsdk.py ~/kbuild/pspdev/psp/sdk/lib/libpspmpeg.a \
    ~/kbuild/pspdev/psp/sdk/lib/libpsputility.a \
    ~/kbuild/pspdev/psp/sdk/lib/libpspuser.a \
    --filter profiles/pes6/analysis/pes6_imports.csv \
    --out profiles/pes6/analysis/pes6_nids_resueltos.csv

# Cargador
cmake -S . -B build/host -DCMAKE_BUILD_TYPE=Release && cmake --build build/host -j2
build/host/loader_test assets/pes6_eboot.elf
```

## App Android

`android/` es la app arm64 (`com.yotakon.pes6recomp`, v1.0.0): elige ISO/carpeta,
extrae los datos a su almacenamiento privado y juega (SDL3 + Vulkan + touch). El
corpus AOT (principal y overlays) se genera solo en CI desde el release privado
`corpus`; nunca se commitea. Detalle en [android/README.md](android/README.md).

## Plan

Ver [docs/ARQUITECTURA.md](docs/ARQUITECTURA.md) y los datos medidos en
[docs/HALLAZGOS.md](docs/HALLAZGOS.md). El HLE de audio esta en
[docs/AUDIO.md](docs/AUDIO.md).

## Licencia

MIT para el código propio. `tools/descifrar_eboot.sh` compila
[pspdecrypt](https://github.com/John-K/pspdecrypt) como herramienta externa; no
se distribuye su código ni binario en este repositorio.

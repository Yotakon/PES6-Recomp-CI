# PES6-RECOMP-PSP

Este proyecto es una bifurcación (fork) de [PES6ANDROIDPORT](https://github.com/haveniiii/PES6ANDROIDPORT), una recompilación estática de PES 6 PSP para Android.

## Propósito del fork

Esta versión no pretende ser una copia uno a uno. El objetivo principal es expandir la funcionalidad mediante la adición de nuevas características.

## Consideraciones de licencia y derechos de autor

El código base se distribuye bajo la licencia **GPL-3.0**, que se mantiene por herencia. Sin embargo, es importante aclarar:

- **Creaciones independientes:** las nuevas adiciones son desarrollos propios y no forman parte de la obra original.
- **Titularidad de Konami:** todos los derechos del juego base pertenecen a Konami. Este fork no busca, bajo ninguna circunstancia, infringir la propiedad intelectual, distribuir material protegido sin autorización ni presentarse como un producto oficial.

---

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

**Actualizado el 2026-12-07.** El port **arranca en un moto g100 (Android 12) pero
todavía no es jugable**: llega al primer frame sin caerse, el GE solo dibuja con
un rasterizador por CPU de depuración y falta verificar el montaje de overlays
en dispositivo.

- **Corpus AOT**: ELF principal con 4.420 funciones base (4.654 con los 233
  candidatos verificados, 62 % de `.text`) en una unidad por función (17 partes `generated_part_*.cpp`), y AOT de los 23
  overlays con código (34.980 funciones). Todo se genera y compila en CI; el
  APK ya enlaza el corpus principal y el de overlays.
- **HLE**: 229 imports con nombre (175 resueltos con la tabla de NID de PPSSPP) y
  handlers reales de hilos, semáforos, event flags, E/S, savedata, red (stubs
  definitivos), audio SAS/ATRAC3/3+, `sceMpeg` (H.264 con `AMediaCodec` y audio
  ATRAC3+ del PMF) y `sceUtility`.
- **Host Android**: SDL3 + Vulkan + AAudio + touch; app 1.0.0 (ISO/carpeta →
  jugar) publicada en un release por build (`app-v1.0.<run>`).
- **Pendiente**: GE real (texturas, blending, vértices), prueba de overlays en
  dispositivo (`game.ovl` es imprescindible para el bucle principal), mando
  físico y verificar el arranque hasta el menú.

Estado medido, riesgos y plan en [docs/ESTADO.md](docs/ESTADO.md).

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

# NID: tabla de PPSSPP (2.069 funciones) para nombrar los imports del juego
tools/nids_ppsspp.py            # genera profiles/pes6/analysis/psp_nids_ppsspp.csv

# Diagnóstico del log de la app (Descargas/PES6Recomp_log.txt)
tools/leer_log.py PES6Recomp_log.txt
tools/misses_desde_log.py PES6Recomp_log.txt   # [miss] y candidatos de overlay
tools/comparar_trazas.py traza_port.txt traza_ppsspp.txt
tools/oraculo_trazas.sh         # traza de referencia con PPSSPPHeadless

# Iconos del APK (aro dorado simétrico) desde tools/icono_fuente.png
tools/generar_icono.py

# Cargador
cmake -S . -B build/host -DCMAKE_BUILD_TYPE=Release && cmake --build build/host -j2
build/host/loader_test assets/pes6_eboot.elf
```

## App Android

`android/` es la app arm64 (`com.yotakon.pes6recomp`, versión 1.0.<run de CI>): elige ISO/carpeta,
extrae los datos a su almacenamiento privado y juega (SDL3 + Vulkan + touch). El
corpus AOT (principal y overlays) se genera solo en CI desde el release privado
`corpus`; nunca se commitea. Cada build de `main` publica el APK firmado en su
propio release (`app-v1.0.<run>`, «PES 6 Recomp - 1.0.<run>»); los anteriores
se conservan. La app escribe un log en
`Descargas/PES6Recomp_log.txt` (estado, cierres con backtrace nativo y trazas).
Detalle en [android/README.md](android/README.md) y [docs/PROCESO.md](docs/PROCESO.md).

## Plan

Ver [docs/ARQUITECTURA.md](docs/ARQUITECTURA.md) y los datos medidos en
[docs/HALLAZGOS.md](docs/HALLAZGOS.md). El HLE de audio esta en
[docs/AUDIO.md](docs/AUDIO.md); los mods por VFS en [docs/MODS.md](docs/MODS.md) y
los hitos de aceptación en [docs/HITOS.md](docs/HITOS.md).

## Créditos y referencias

- [sp00nznet/psprecomp](https://github.com/sp00nznet/psprecomp): recompilador y runtime base (MIT).
- [haveniiii/PES6ANDROIDPORT](https://github.com/haveniiii/PES6ANDROIDPORT) (GPL-3.0): proyecto original de este fork,
  port de PES 6 PSP a Android por recompilación estática. Sus documentos técnicos (`docs/`) son una referencia
  de diseño y de comportamiento observado del juego. No se ha copiado su código; ver
  [docs/REFERENCIAS.md](docs/REFERENCIAS.md).
- [PPSSPP](https://github.com/hrydgard/ppsspp): referencia de comportamiento.
- [John-K/pspdecrypt](https://github.com/John-K/pspdecrypt): descifrado del EBOOT.

## Licencia

GPL-3.0 (ver [LICENSE](LICENSE)), heredada de PES6ANDROIDPORT. Las adiciones propias
de este fork se publican bajo la misma licencia. `tools/descifrar_eboot.sh` compila
[pspdecrypt](https://github.com/John-K/pspdecrypt) como herramienta externa; no
se distribuye su código ni binario en este repositorio.

## Licencia

GPL-3.0 (ver `LICENSE` y `NOTICE`).

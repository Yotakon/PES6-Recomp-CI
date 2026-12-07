# Arquitectura

Base: **PSPRecomp** (MIT), fork `Yotakon/PSPRecomp` como submódulo en
`third_party/PSPRecomp`, hoy en el commit `72e0642` (rama `pes6-integrado`, con
el dispatcher de overlays por `(overlay_id, pc)` y el hook previo a los imports;
el análisis inicial se hizo sobre `cd5dad6`, base `f6e7d415`). De ahí salen el
decodificador Allegrex, el emisor C++, el runtime
(memoria, hilos, HLE) y `psp_analyze`/`psp_recomp`. Todo lo específico del
juego es propio: `profiles/pes6` (config, análisis, bootstrap y host Android). No
se reutiliza ningún perfil de otro título ni código ya recompilado de terceros.

## Módulos y orden de implementación

| Fase | Módulo | Contenido | Criterio de salida |
| --- | --- | --- | --- |
| 0 | `tools/` | Descifrado, ELF, overlays, imports | Hecho (`elf_info.py`) |
| 1 | `src/loader` | Imagen de memoria 32 MB, carga del ELF y de overlays desde AFS, reloc por sección | El ELF se carga en las direcciones reales y `main` arranca |
| 2 | `src/cpu` | Decodificador Allegrex (MIPS32r2 + MMI) y VFPU; emisor C++ por función; tablas de salto | 3.930+ funciones generadas y compilando |
| 3 | `src/runtime` | Hilos, semáforos, alarmas, DMA, `sceIo`, `sceCtrl`, `sceDisplay`, timers | Bucle de `ThreadManForUser` funcionando |
| 4 | `src/ge` | Comandos GE (display lists) → Vulkan/GLES; texturas, blending, vertex formats | Menú 2D |
| 5 | `src/audio` | `sceSasCore`, `sceAudio`, ATRAC3+ (`sceAtrac3plus`), XA/RIFF | Música y efectos |
| 6 | `src/video` | `sceMpeg` (PSMF/MPEG-2 + audio ATRAC3+) | Cinemáticas |
| 7 | `src/host` | SDL3: ventana, mandos, touch, guardado | App jugable (hoy: arranca, sin GE real) |

## Decisiones

- **Direcciones reales**: el guest se ejecuta en su mapa original
  (`0x08804000` y siguientes). Así los punteros del juego y los overlays son
  válidos sin traducción, y cualquier dump de PPSSPP sirve como oráculo.
- **AOT puro**: el decodificador emite C++ con una función por dirección; nunca
  hay intérprete en el binario final. Para depurar se puede añadir un
  intérprete de referencia solo en herramientas, no en el APK.
- **HLE por NID**: cada import se resuelve por `(módulo, NID)`, con la tabla
  generada desde `.lib.stub` en tiempo de build.
- **GE como backend**: el juego no escribe registros de GPU directamente: manda
  display lists. Se procesan en un hilo de render y se traducen a Vulkan.
- **Overlays bajo demanda**: los 36 `MWo3` viven en `over.afs` (no en
  `0_text.afs`); el HLE de E/S registra el módulo cuando una lectura solapa su
  cabecera y se despacha por `(overlay_id, pc)`; las direcciones compartidas
  impiden usar la dirección como clave.
- **Mods por VFS**: los `.afs` de bloques se abren a través de `vfs.cpp`
  (tabla parcheada + entradas añadidas); `over.afs` queda fuera. Ver MODS.md.

## Rendimiento y legalidad

- El APK no incluye datos: se pide la ISO `ULES00476` al arrancar y se leen
  `0_text.afs`/`0_sound.afs` de la copia del usuario.
- El código C++ generado desde el ELF es derivado del juego: no se publica.
  El repositorio solo lleva herramientas, perfil y host.

## Riesgos

- VFPU y GE concentran la dificultad; sin ellos no hay ni menú.
- `sceMpeg` está implementado en el código del juego con sus propios buffers;
  cualquier desviación de tamaños rompe la decodificación.
- Los overlays comparten direcciones: el análisis debe ser por imagen, no por
  mapa global.

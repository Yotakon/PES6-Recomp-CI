# Estado y auditoria (actualizado 2026-12-07) - recomp de PES 6 PSP para Android ARM64

Auditoria de la cadena completa sobre el ELF local (`ULES00476`, SHA-256
`c3975f60...19d9ab`). El repositorio no incluye el ELF ni el corpus generado.

## Veredicto

| Fase | Estado | Detalle |
| --- | --- | --- |
| 0. Herramientas | Hecha | Descifrado, ELF, overlays e imports |
| 1. Cargador | Hecha | Imagen de 21 MB en direcciones reales |
| 2. AOT del ELF principal | En curso | 4.421 funciones, una unidad AOT por función agrupadas en 17 partes `generated_part_NNNN.cpp` (ver «Corpus AOT por función»); 233 candidatos verificados; faltan 870 solo-prólogo; AOT de los 23 overlays generado y compilado en el APK por CI |
| 3. Runtime/HLE | En curso | 229 stubs + 31 core + ModuleMgr, sceUtility y sceMpeg reales |
| 4. GE | En curso | Backend por GPU (`ge_raster` entrega triángulos, `ge_gpu_vk` dibuja en Vulkan con caché de pipelines y texturas, `Presenter` presenta sin pasar por CPU): frame 1:1 con el oráculo, presentación 16:9, texturas 565/5551/4444/8888/CLUT, TWRAP y alpha test; la ruta CPU (`PES6_GE_GPU=0`) queda de depuración. Falta ritmo correcto (menús 60, partido 30 FPS) y transiciones de ventana |
| 5. Audio | En curso | sceAudio + sceSasCore con PCM real y salida AAudio; ATRAC3+ silencioso |
| 6. Video | En curso | sceMpeg decodifica H.264 de `assets/pes6.pmf` con AMediaCodec + AImageReader (RGBA8888 al buffer del guest); demuxer PSMF probado contra ffmpeg (2.698 AU = 2.698 frames). Audio ATRAC3+ del PMF (stream 0xBD, AU de 8+744 B) decodificado a PCM con el decoder de PPSSPP, verificado contra ffmpeg (diferencia media 0,5 sobre RMS 2.677); `sceMpegAtracDecode` entrega 2048 muestras por AU. Sin probar en dispositivo; fallback a frames/silencio |
| 7. Host Android | En curso | App 1.0.0 (SDL3, Vulkan, touch, ISO/carpeta) en un release por build (`app-v1.0.<run>`); corpus solo en CI; arranca en moto g100 sin caerse, aún no jugable |

El proyecto ya es un port que arranca (2026-12-07): HLE de plataforma casi
cerrado, corpus y overlays compilados en el APK y host Android funcional. Lo que
separa del juego jugable es el ritmo de frames (menús a 60 FPS y partido a 30,
medido con `[fps]`/`[perf]`), las transiciones de ventana, verificar los
overlays en dispositivo y el mando fisico. El GE ya dibuja por GPU (2026-12-09).

## Resumen de pendientes (2026-12-07)

1. **GE real**: texturas, blending, formatos de vertice y presentacion fiel; hoy
   el juego solo pinta un clear negro y 8 colores de depuracion.
2. **Overlays en dispositivo**: comprobar lecturas de `over.afs`, montaje
   (`[ovl]`) y que `game.ovl` entre en el bucle principal. El dispatcher
   `(overlay_id, pc)` vive en el submodulo (`pes6-integrado`).
3. **Arranque hasta el menu**: verificar `[seq]`, bloqueos y `[miss]` con
   `tools/misses_desde_log.py` y compararlos con PPSSPP (`tools/comparar_trazas.py`).
4. **Entrada**: mando fisico, sticks y L2/R2; bits extra de `sceCtrl`.
5. **HLE menor**: dialogos `MsgDialog`/OSK sin interfaz, ATRAC fuera de 44.100 Hz
   en silencio, red como stubs definitivos.

## Fallos que bloqueaban la fase 2 (corregidos)

### 1. `psp_recomp` leia instrucciones como bytes

`psp_recomp <ELF> <csv> <salida>` espera tres columnas posicionales:

```
nombre, direccion, tamano_en_bytes(hex)
```

El CSV de `psp_analyze` trae `name,address,instructions,...`. Al pasarlo tal
cual, `"60"` se interpretaba como `0x60` = 96 B (24 instrucciones) en vez de
60 instrucciones (240 B). Resultado medido antes del arreglo:

- 4.219 de 4.470 funciones truncadas.
- 139.807 de 261.845 instrucciones generadas (53,4 %).
- `sub_08804000` terminaba en `0x0880405C` en vez de `0x088040EC`.
- `sub_0898EC08` terminaba en el `mfc1` y saltaba a `0x0898EC0C` sin registrar.

Arreglo: `tools/preparar_csv_aot.py` convierte el CSV a `name,address,size`
(`instructions * 4`, que incluye los delay slots) antes de invocar el generador.
`generar_aot.sh` lo llama siempre.

### 2. Registro duplicado en cada unidad

`psp_recomp` en modo manual escribe en **cada** unidad:

- una copia de los 229 wrappers `static void import_N(...)`;
- una definicion de `void register_generated_functions(Runtime&)`.

Junto al `generated_registry.cpp` propio, el enlace falla con 15 definiciones
del mismo simbolo:

```
duplicate symbol: psprecomp::register_generated_functions(psprecomp::Runtime&)
```

Arreglo: `tools/limpiar_unidad_aot.py` elimina de cada `part_NNNN.cpp` esos dos
bloques (con conteo de llaves que respeta cadenas y comentarios). El registro
unico lo sigue generando `tools/registro_aot.py`.

### 3. Limite de `.text` incorrecto

`.text` termina en `0x08998A0C`, no en `0x08998B9C`. El limite anterior incluia
los primeros 50 stubs de import (`jr $ra` de 8 B) como si fueran funciones.
`filtrar_funciones.py` usa ahora el final real. Eso baja el corpus de 4.470 a
**4.420 funciones** y evita registrar stubs que ya cubre la tabla de imports.

## Verificacion de la cadena (2026-12-04)

- `pes6_native` enlaza y arranca. El binario completo (corpus + overlays +
  resume) pesa **452 MB** y registra **98.141 funciones**; con `--run 10000000`
  completa 10 M de despachos con 5 hilos (user_main + 3 kt + principal).
- `--run`/`--trace` son el punto de entrada; el perfil registra los 229 stubs,
  los handlers de núcleo, audio, GE y `hle_extra` (ModuleMgr, sceUtility,
  sceMpeg). El arranque hasta el menú jugable sigue sin verificar.
- El corpus ya no se trunca: `sub_08804000` cubre sus 60 instrucciones
  (`0x08804000`-`0x088040EC`) y `sub_0898EC08` ejecuta su `jr $ra`.
- Build GE: `PES6_GE_SOURCES` se define después de `PES6_PROFILE_DIR` y se
  compila en `pes6_ge_objects`; antes faltaba `ge_present.cpp` en el enlace
  (`undefined symbol pes6_ge_set_framebuffer`).

## Cobertura real del ELF principal

| Metrica | Valor |
| --- | --- |
| `.text` | `0x08804000`-`0x08998A0C`, 1.657.356 B (414.339 instrucciones) |
| Funciones AOT | 4.421 base; 4.654 con los 233 verificados |
| Instrucciones AOT | 261.803 base; 274.616 con verificados |
| Bytes cubiertos (union) | 1.029.364 de 1.657.356 (62,1 %) |
| C++ generado | 15 lotes / 40 MB base; 16 lotes / 42 MB con verificados |
| Prologos `addiu sp,sp,-N` | 3.930: 2.821 cubiertos, **1.109 en huecos** |
| Destinos `jal` unicos | 5.080 en todo `.text`: 4.038 dentro, 208 stubs, **834 en overlays**; 454 de ellos desde el corpus AOT |

Los 1.109 prólogos de los huecos **no son todos funciones de tabla de salto**.
`tools/tablas_salto.py` los cruza con tablas, punteros y constantes:

| Evidencia | Candidatos |
| --- | --- |
| Puntero absoluto en `.data` | 214 |
| Tabla de salto + puntero en `.data` | 22 |
| `lui`+`ori/addiu` inmediato | 3 |
| Solo prólogo (sin referencia estática) | **870** |

Hay 180 tablas de salto detectadas (1.769 destinos absolutos), pero casi todos
sus destinos son bloques internos de funciones ya cubiertas: solo 22 coinciden
con un prólogo de hueco y esos 22 también tienen puntero en datos. Los 233
candidatos con referencia estática y sin instrucciones no soportadas están en
`pes6_prologos_verificados.csv`; los 1.109 completos, en
`pes6_prologos_hueco.csv`. Los 870 sin referencia son candidatos (código muerto
o punteros cargados desde los AFS en tiempo de ejecución); no se añaden por
defecto. Los destinos `jal` fuera del ELF principal son 834 (454 desde el
corpus AOT) y se reparten así (destinos únicos, no sitios de llamada):

| Ventana | Destinos | Overlays que comparten ventana |
| --- | --- | --- |
| `0x08D4E800` | 539 | `game.ovl`, `league_common`, `select`, `defaultdataset`, `lobby` |
| `0x08CD5800` | 110 | `select1`, `formation` |
| `0x08C16000` | 100 | `leagueWork`, `netlib`, training_* |
| `0x08D17800` | 41 | `enter`, `title`, `bootset`, `result`, `ending`, `training_free`, `mc_conv` |
| `0x090CB800` | 26 | `training_common`, `realcondition*` |
| `0x090FD800` | 11 | `ime`, `area4_dummy` |
| `0x08AA6000` | 7 | `memorycard`, `gameanime2_dummy` |

`game.ovl` es imprescindible incluso para el bucle principal, no solo para el
menú. Sin AOT de overlays el binario se detiene en la primera llamada.

## Estado del bootstrap

- `pes6_native <ELF>` carga, registra y cuenta; `--run N` / `--trace N` ejecutan.
- El contexto inicial se fija con un hook de pre-despacho: `$gp` del módulo,
  `$sp=0x09F00000`, `$ra=0`. El entry `0x089943DC` ya no falla en la primera
  escritura.
- El perfil registra **229 stubs HLE** generados (`hle_stubs.cpp`), **31
  handlers reales** de arranque (`hle_core.cpp`: SysMem, ThreadMan, IoFileMgr,
  sceCtrl, sceDisplay, tiempo y ficheros) y, cuando se añade la llamada
  `pes6_install_audio_hle(rt)`, **40 handlers de audio** (`hle_audio.cpp`:
  sceAudio, sceSasCore y sceAtrac3plus). Tambien hay 26.435 trampolines de
  reanudacion (`resume_stubs.cpp`). El arranque completo sigue sin verificar.
- `config/pes6_ules00476.toml` y `config/pes6/title.toml` son declarativos: ningun
  script los lee. Las rutas y direcciones estan duplicadas en los scripts.

## HLE extra: ModuleMgr, sceUtility y sceMpeg (2026-12-06)

Se añade `profiles/pes6/host/hle_extra.cpp`, registrado al final de
`pes6_install_core_hle()` para sustituir los stubs de estos tres módulos.

- **ModuleMgrForUser (5 NID)**: `sceKernelGetModuleId` (1),
  `sceKernelGetModuleIdByAddress`, `sceKernelStopModule`,
  `sceKernelUnloadModule` y `sceKernelStopUnloadSelfModuleWithStatus`. El HLE
  anterior trataba `0x2E0911AA` como load module; en realidad es unload.
  Los overlays que el loader del juego monta se registran con
  `pes6_note_overlay_module()` (ventana + tamaño); `GetModuleIdByAddress`
  devuelve el UID del overlay y Stop/Unload lo liberan.
- **sceUtility (17 NID)**: guardado en `assets/ms0/PSP/SAVEDATA/<juego><save>/`;
  modos save/autosave/write, load/autoload/read y delete/erase. Estado
  `2 → 3 → shutdown → 4`. `sceUtilityGetSystemParam*` devuelve PAL/inglés
  (date=DDMMYYYY, language=English, O confirma). MsgDialog y OSK se completan
  solos; LISTLOAD/LISTSAVE/LIST/LISTDELETE rellenan las listas desde el
  directorio y SIZES/GETSIZE informan de espacio libre; FILES rellena
  `fileList`. Al guardar se escribe `PARAM.SFO` y los `ICON0.PNG`,
  `ICON1.PMF`, `PIC1.PNG` y `SND0.AT3` que aporte el juego.
- **Resto de plataforma**: UMD (disco presente/listo, activar/desactivar y
  callbacks), power/suspend/volatile mem, RTC local, USB como error definitivo,
  InterruptManager, Stdio (fds 0/1/2), Io chdir/ioctl/rename y LoadExec
  (`sceKernelExitGame` detiene el host).
- **ThreadMan extra**: event flags reales (create/set/clear/wait/delete/refer),
  callbacks, alarmas, sleep/wakeup, prioridad, exit y delete de hilo.
- **sceMpeg (24 NID)**: `Init/Finish`, `QueryMemSize`, `Create/Delete`,
  ringbuffer (`QueryMemSize/Construct/Destruct/Put/AvailableSize`), streams,
  `InitAu/GetAvcAu/GetAtracAu`, y `AvcDecode*` decodifica H.264 real con
  `AMediaCodec` (`avc_decoder.cpp`); `AtracDecode` entrega el audio ATRAC3+ del
  PMF (ver la fila de vídeo de la tabla de fases). Sin probar en dispositivo.
- **Red (27 NID)**: `sceNet`, `sceNetAdhoc`, `sceNetAdhocctl`,
  `sceNetAdhocMatching` y `sceWlanDrv` son stubs definitivos. Init/Connect/
  Create/Start/Send/Recv devuelven `0x80410B01`; Term/Stop/Delete/Disconnect
  devuelven 0. `sceNetGetLocalEtherAddr` y `sceNetEtherNtostr` dan una MAC
  local; `sceNetAdhocctlGetState` da 0 y `sceWlanGetSwitchState` 0 (WLAN off).
- Los nombres de los NID se resuelven con `tools/nids_pspsdk.py` a partir de
  los `.a` de pspsdk: `pes6_nids_resueltos.csv` cubre **225 de los 229**.
- Prueba de humo (`build/tmp/test_hle_extra.cpp`, no versionada):
  ModuleId=1, guardado 16 B, load 16 B, lista, estado 2/3/4, overlay por
  direccion, `sceMpegCreate`/frame negro con Y=16/Cb=128 y red con error
  definitivo → `HLE_EXTRA_OK`. En el binario completo el
  arranque llega a 10 M de despachos con 5 hilos; para ejercitar guardado/
  sceMpeg hace falta pasar del menú (input).

## Imports

- 229 NID en 28 modulos. Concentracion: ThreadMan 31, sceMpeg 24, sceSasCore 21,
  sceUtility 17, IoFileMgr 17, sceGe_user 11, sceAtrac3plus 10, sceAudio 9.
- `pes6_imports.csv` nombra los **229 NID**. `tools/nids_pspsdk.py` (pspsdk,
  225 en `pes6_nids_resueltos.csv`) y `tools/nids_ppsspp.py` (tabla de PPSSPP,
  2.069 funciones en `psp_nids_ppsspp.csv`) los resuelven; con la segunda se
  nombraron 175 imports y el log de stubs muestra el nombre. `tools/hle_stubs.py`
  regenera `hle_stubs.cpp`.
- El perfil importa el HLE de `ThreadManForUser`, `IoFileMgrForUser`,
  `SysMemUserForUser`, `ModuleMgrForUser`, `LoadExecForUser`, `UtilsForUser`,
  `sceCtrl`, `sceDisplay` y `sceGe_user` antes de poder dibujar nada.

## Overlays

- Extraidos y analizados con `tools/extraer_overlays.py`: **36 modulos `MWo3`
  reales + `area4_dummy`** (id 0x23) que el EBOOT declara pero no tiene payload;
  comparte ventana con `ime.ovl` en `0x090FD800`.
- Perfil propio en `profiles/pes6/overlays/`: `analysis/pes6_ovl_*`, scripts de
  analisis/AOT, `host/overlay_aot.hpp` y `generated/` (ignorado por git).
- El contenedor es `over.afs` (9.666.560 B), no `0_text.afs`. Formato en
  [HALLAZGOS.md](HALLAZGOS.md#overlays-overafs-y-formato-mwo3-2026-12-04);
  `analysis/ovl/elf/<nombre>.elf` tiene `.text` en `load` y `.data` en
  `load + text + 0x40`, listo para `psp_analyze`/`psp_recomp`.
- 23 modulos con codigo y 13 de datos/heap. Texto 7.060.412 B, datos
  1.704.388 B, bss 15.724.928 B; **34.980 funciones** y 91,6 % del texto
  cubierto. `game.ovl` concentra 3,45 MB de texto y 12.011 funciones.
- `jal` dentro de funciones: 124.228; 14.110 van al texto de otro overlay y
  20 son sospechosos. El EBOOT tiene 834 destinos fuera de `.text`/stubs
  (454 desde el AOT actual); 387 coinciden con una funcion descubierta.
- **AOT de los 23 modulos de codigo generado** en
  `profiles/pes6/overlays/generated/` (ignorado por git): 27 unidades para
  `game.ovl` con semillas reducidas (610.639 instrucciones) y el resto con el
  mapa heuristico. El HLE construye el indice del TOC de `over.afs` (36 pares
  `(bloque,n_bloques)` en unidades de 0x800) al abrir y registra el modulo
  cuando una lectura solapa su cabecera; la lectura de 2048 B del arranque es
  solo el TOC, y sin entrada el juego no pide ningun modulo. El dispatch
  `(overlay_id, pc)` y el montaje real ya estan (commit 359d58d); falta
  ejecutarlo en dispositivo: el corpus de overlays ya se compila dentro del APK
  (workflow `android`, input `corpus_tag`).
- El `psp_0_text.afs` local (673.185.792 B) sigue sin identificar (no es un AFS
  estandar), pero ya no bloquea: los overlays estan en `over.afs`.

## Riesgos y decisiones abiertas

1. **HLE**: ya existen 229 stubs y 31 handlers reales de arranque. El coste
   restante es GE, audio y vídeo; el perfil VCS del framework tiene 226 registros
   HLE (MIT), pero la política del repo dice no reutilizar perfiles de otros
   juegos. Decisión: mover el HLE genérico de plataforma a `src/hle` del
   framework (o a un módulo compartido) en vez de duplicarlo por perfil.
2. **Prólogos sin referencia**: 870 candidatos no tienen tabla ni puntero
   estático. Hay que decidir si son código muerto o se cargan desde los AFS; no
   conviene añadirlos a ciegas. Los 233 verificados ya están identificados.
3. **VFPU**: resuelto. El decoder mapea ya el grupo VFPU4 g1 op 28-31
   (`vi2uc/vi2c/vi2us/vi2s`, con `vi2uc.q` en `0x08990164`) y el runtime
   reproduce el truncado de bits de PPSSPP; `sub_08990150` entra en el corpus.
   Tambien se baja `break` (`0x000001CD`) como no-op de depuracion: eran las 24
   unicas instrucciones no soportadas que quedaban en `.text`.
4. **Memoria**: el juego reserva 21 MB de los 32 MB; el .bss del host y los
   buffers de GE/audio no pueden crecer sin cuidado.
5. **Legal/reproducibilidad**: el corpus generado está ignorado por git, pero CI
   lo regenera en cada build desde el ELF de la release privada `corpus` y las
   semillas versionadas, así que las roturas del generador se detectan en CI. El
   `generated.zip` de la app queda como respaldo (`source=release`). Detalle en
   [PROCESO.md](PROCESO.md).
6. **Pin de pspdecrypt**: `descifrar_eboot.sh` clona `HEAD`; el SHA del ELF solo
   se reproduce si se fija el commit de la herramienta.

## Plan recomendado

1. **Cerrar fase 2**: compilar/verificar el corpus con los 233 candidatos
   verificados (el CSV merge ya se genera con `--merge`), decidir si los 870
   solo-prólogo son código muerto o se cargan desde los AFS y revisar los
   overlays. Los lowers VFPU y `break` ya están cubiertos por tests sintéticos.
2. **Arranque**: verificar `--run`/`--trace` con el hook de contexto y el HLE de
   arranque; localizar la primera función/overlay que falte.
3. **HLE de arranque**: ModuleMgr, sceUtility (guardado) y sceMpeg ya tienen
   implementación; quedan las listas de guardado, la verificación de ThreadMan/
   IoFileMgr/SysMem y los stubs de GE para el primer frame.
4. **Overlays**: extraidos, con AOT por modulo compilado en el APK, dispatcher
   `(overlay_id, pc)` y montaje real. Siguiente paso: verificarlos en
   dispositivo (lecturas de `over.afs`, `[ovl]`, entrada de `game.ovl`).
5. **GE**: display lists a Vulkan/GLES; texturas, blending y formatos de vértice.
6. **Audio/vídeo/input**: HLE de audio base en `profiles/pes6/host/hle_audio.cpp`
   (sceAudio + sceSasCore reales, ATRAC3/3+ reales, sink opcional y volcado PCM;
   ver [AUDIO.md](AUDIO.md)) y salida AAudio del dispositivo en
   `audio_device.cpp`. sceMpeg decodifica H.264 (AMediaCodec) y el audio ATRAC3+
   del PMF; falta probarlos en dispositivo, el mando fisico y los sticks.
7. **Host Android**: hecho en lo basico (SDL3, APK release firmado, ISO/carpeta);
   queda mando fisico, menu overlay y pulido tras las pruebas en dispositivo.

## Reproducir

```sh
# 1. framework
cmake -S third_party/PSPRecomp -B build/psprecomp -G Ninja -DPSPRECOMP_PROFILE=""
ninja -C build/psprecomp psp_analyze psp_recomp

# 2. analisis y filtro (.text real: 0x08804000-0x08998A0C)
build/psprecomp/psp_analyze assets/pes6_EBOOT.ELF build/pes6/analysis/report.json
python3 tools/filtrar_funciones.py profiles/pes6/analysis/pes6_functions.csv \
        profiles/pes6/analysis/pes6_functions_aot.csv 0x08804000 0x08998A0C

# 3. corpus (convierte instructions->size y limpia el registro duplicado)
profiles/pes6/scripts/generar_aot.sh

# 4. binario
cmake -S . -B build/all -G Ninja -DCMAKE_BUILD_TYPE=Release
ninja -C build/all -j2 pes6_native
build/all/pes6/pes6_native assets/pes6_EBOOT.ELF
```


## HLE completo y bloqueo actual (2026-12-06)

- HLE de plataforma practicamente cerrado: **~188 handlers** (ThreadMan completo,
  ModuleMgr con registro de overlays, savedata SFO/iconos/FILES, red como stubs
  definitivos, GE 11 NID, audio SAS/ATRAC, `sceUtility`/`sceMpeg`).
- Scheduler cooperativo con semaforos, delays y **vblank a 60 Hz**; el bucle
  duerme hasta el proximo vencimiento si todos esperan.
- Fallos de E/S corregidos: `sceIoOpenAsync` devuelve el **fd** como resultado
  (antes 0) y `umd0:` entrega la longitud pedida (antes 0 bytes, bucle infinito).
- Assets necesarios: `0_sound.afs`, `0_text.afs`, `e_text.afs`, `pes6.pmf` y
  `over.afs` (extraidos con `tools/extraer_iso.py` / `tools/preparar_assets.sh`).
- **Arranque hasta display:** crea los hilos reales (`user_main` 4096,
  `kt thread` 4098-4100, `At3 Sound Thread` 4103), abre AAudio, encola listas GE
  y llama a `sceDisplaySetFrameBuf` (0x04044000, 512 px, 5551). El Presenter
  Vulkan produce un PPM 512x272 (`ok=1`). El raster CPU de las listas GE
  (`src/ge/ge_raster.cpp`) ya escribe en la VRAM del guest: 16 triangulos y
  pantalla completa por lista, **8 colores de depuracion** (el juego solo pinta
  un clear negro). El arranque hace 3,5 M despachos sin ningun PC sin traducir
  (6.632 semillas) **sin saltar el hilo At3**: las unidades calientes del corpus
  (99, 93, 15) se compilan con `-O2` y su slice baja de 2.696 a 145 ms.
- **Generador:** la "regresion" de 130 s a >9 min era el `taskset -c 0-3`; en los
  nucleos grandes el corpus completo tarda 27 s tras quitar el `replace` O(n^2)
  de `lower_constant_gpr_writes` (salida identica). El fork corrige ademas
  `b`/`beql` incondicionales sin fallthrough, alineacion de destinos y el
  reseteo de `yield_requested_` entre `run()`. Numeros en
  [RENDIMIENTO.md](RENDIMIENTO.md#mediciones-del-generador-2026-12-06).
- **Corpus/CI:** el corpus principal se genera en CI (`build-corpus.yml`,
  `source=elf`) desde `pes6_EBOOT.ELF` (release privada `corpus`) y
  `pes6_semillas_auto.csv` con `psp_recomp --auto`; la app Android queda como
  opcion local. Flujo y validacion en [PROCESO.md](PROCESO.md).
- Criterios de aceptacion en [HITOS.md](HITOS.md) y metodologia de perfilado en [RENDIMIENTO.md](RENDIMIENTO.md).

## Host Android con SDL3 y modo jugar (2026-12-06)

Se añade un host de juego dentro del APK, sin tocar el corpus ni el HLE de
`hle_core.cpp`:

- **Ventana/presente**: `PlayActivity` extiende `org.libsdl.app.SDLActivity`
  (SDL3 3.4.22, `FetchContent` con SHA256 y clases Java de la misma version).
  `SDL_main` crea una ventana 512x272 con `SDL_WINDOW_VULKAN`, obtiene el
  `ANativeWindow*` de la propiedad `SDL_PROP_WINDOW_ANDROID_WINDOW_POINTER` y lo
  pasa a `Presenter::init(w, h, window)`.
- **`src/ge` (unico cambio permitido)**: `VulkanOffscreen` acepta un cuarto
  parametro `native_window`. Con el crea `VK_KHR_android_surface` +
  `VkSwapchainKHR`; con 0 conserva la superficie headless. Para que el blit
  final no convierta formato, se consulta el formato de la superficie **antes**
  de crear la imagen de color y se usa el mismo en render pass, imagen y
  swapchain; ademas se elige una cola con `vkGetPhysicalDeviceSurfaceSupportKHR`
  si existe. Los tests `ge_vk_*`/`ge_present_test` siguen usando headless.
- **Input**: `profiles/pes6/host/input.cpp` registra de nuevo
  `sceCtrlReadBufferPositive` (0x1F803938) y `sceCtrlPeekBufferPositive`
  (0x6A2774F3) **despues** de `pes6_install_core_hle`; `Runtime::register_hle`
  reemplaza la entrada del core, asi que `hle_core.cpp` queda intacto. Estado
  atomico: `pes6_set_buttons(mask)` (touch, JNI) OR
  `pes6_set_gamepad_buttons(mask)` (SDL). `TouchPadView` hace multitouch real y
  solo consume los dedos que caen en un boton.
- **Scheduler**: `profiles/pes6/host/play.cpp` es un punto de entrada nuevo que
  reutiliza Runtime, HLE y GE; alterna slices (`PES6_SLICE_DISPATCH`, por
  defecto 8.000 despachos) con `SDL_PollEvent`, presenta al recibir
  `pes6_take_frame_pending()` y recrea el Presenter si la superficie se pierde.
  No modifica `main.cpp` (el host de consola sigue igual).
- **Assets**: `AssetPreparer`/`Iso9660` (Kotlin) copian desde un arbol SAF
  (`PSP_GAME/USRDIR`) o extraen de una ISO 9660 a `filesDir/assets`
  (`0_sound.afs`, `0_text.afs`, `e_text.afs`, `pes6.pmf`, `over.afs`) y el
  `pes6_EBOOT.ELF` descifrado. El host hace `chdir(filesDir)` porque el HLE abre
  rutas relativas `assets/...`. Si falta algo se muestra la lista exacta; el
  ELF de la pestaña Generar se reutiliza automaticamente.
- **Audio**: se reutiliza `audio_device.cpp` (AAudio, API 26+), abierto antes
  del primer slice y cerrado al salir.
- **CI**: `android.yml` instala NDK r27c, CMake/Ninja y `glslang-tools`; el
  input `corpus_tag` descarga `generated.zip` del release privado y compila el
  APK jugable (234 unidades a `-O0`, 99/93/15 a `-O2`, `-j2`). Sin
  `corpus_tag` se valida el APK host/shell (SDL3 + superficie + input). Los
  shaders GE se generan en el build del APK, asi que `glslangValidator` es
  obligatorio.
- **Estado**: APK compilado en CI (workflow android, run
  47721199385, commit f81bb69): 35 MB, `libpes6play.so` de 86,8 MB con las 234
  unidades AOT y `SDL_main`/JNI resueltos; release `app-v0.6.0` (hoy sustituido por la app 1.0.x, un release por build). El APK shell
  (sin corpus) se valida en cada push y ahora enlaza todo el host gracias a los
  punteros volatile de `play.cpp`. El detalle de uso esta en
  `android/README.md`. **No es jugable aun**: sin prueba en dispositivo, arranque a menu sin verificar y,
  hasta incluir el AOT de overlays, estos son stubs. Limitaciones:
  overlays sin AOT (stub), ISO solo 9660 y posible perdida de swapchain al
  volver de segundo plano (se recrea el Presenter).

## Pendientes (2026-12-07)

- **Mando fisico, sticks y L2/R2 (Android)**: pendiente para despues de la
  1.0.0. SDL3 `GameController` con hotplug; dpad/cruz/circulo/cuadrado/
  triangulo/L/R/Start/Select a `sceCtrl`; sticks a `lx/ly` (0-255, centro 128,
  deadzone); L2/R2 como alias de L/R o para abrir el menu overlay. Antes hay que
  verificar que bits extra espera el juego (`sub_08994E68` y HLE de `sceCtrl`).
- **Menu launcher/overlay**: concepto de pantalla de configuracion previa al
  juego y boton flotante/combo para abrirla en partida; no entra en 1.0.0.

## Primeras pruebas en dispositivo (2026-12-07, moto g100, Android 12)

- Log en `Descargas/PES6Recomp_log.txt`: estado Kotlin (`[app]`), `[crash]` con
  senal y backtrace nativo, ejecucion anterior conservada y traza `[seq]`.
- Cierre al arrancar: desbordamiento de pila. El encadenado AOT
  (`invoke_chained_call`, hasta 48 niveles entre `recomp_unit_0037/0038`, codigo
  `-O0`) agotaba la pila de ~1 MiB del hilo de `SDL_main`. Corregido: el host
  corre en un hilo de 512 MB (`e9dc7bd`).
- Con la pila corregida el juego corre sin caerse, pero quedaba en `estado=0`
  (~1 frame/s, 3 listas GE por segundo): el NID `0x9C6EAAD7` es
  `sceDisplayGetVcount`, no una espera de vblank. Dormir en cada llamada y no
  devolver un contador creciente dejaba el tiempo de frame del juego en 0.
  Corregido en `0f19248` (contador `now_us()/16666` sin bloquear).
- Auditoria de NID del HLE (hilos, semaforos, event flags, IO, audio, sas,
  atrac, mpeg, umd, utils): el resto coincide con la tabla de NID de PSP.
- Sin llamadas a stubs provisionales (`[hle-stub]`) en los primeros 30 s.
- Siguiente: ver con el APK posterior a `0f19248` si `[seq]` cambia de estado y
  si aparecen lecturas de `over.afs` (montaje de overlays).


## Revision del HLE (2026-12-07)

- **`sceKernelWaitThreadEnd`/`CB`**: ahora bloquean hasta que el hilo termina
  (`ExitThread`, `Delete/TerminateDeleteThread` o retorno a `pc=0` en el
  scheduler, via `pes6_thread_ended`). Hilo dormido, ya terminado o desconocido
  devuelve 0; con timeout 0 y el hilo vivo, `0x8002012E`.
- **Event flags**: ya eran reales (`install_thread_extras` sustituye las
  entradas viejas); se borraron los `ret0` muertos que sobraban en `hle_core.cpp`.
- **ATRAC**: el decoder acepta ATRAC3+ y ATRAC3 (fmt `0x270`, 1024 muestras por
  bloque, retardo 0x45), mono o estereo, 44.100 Hz y cualquier `block_align`
  hasta 2048. La salida es siempre estereo s16 (el mono se duplica). Lo que no
  sea ATRAC3/3+ a 44.100 Hz sigue en silencio.
- **MsgDialog/OSK**: permanecen en estado 2 un tiempo minimo (0,4 s y 0,3 s)
  antes de pasar a 3; MsgDialog escribe `buttonPressed` (Si/OK, o No si el
  dialogo Si/No marca "No por defecto"). Siguen sin dibujarse ni leer entrada.
- Sin probar en dispositivo; compilacion verificada con `-fsyntax-only` de
  `hle_core`, `hle_extra`, `hle_audio`, `pmf_audio`, `atrac_decoder` y `main`.


## Cambios de 2026-12-07 (host, CI y herramientas)

- **App 1.0.0** (`aec52ef`): un solo uso (ISO/carpeta -> jugar), `GameActivity`
  como launcher y scheduler que no cierra el juego al morir el hilo de arranque
  (uid 1). El host corre en un hilo de 512 MB.
- **Log en Descargas** (`PES6Recomp_log.txt`): estado Kotlin `[app]`, `[crash]`
  con senal y backtrace nativo, ejecucion anterior conservada, traza `[seq]` de
  escenas e hilos, `[hle-stub]` en la primera llamada a cada stub provisional y
  hasta 256 `[miss]` (`tools/misses_desde_log.py` los resume y propone
  candidatos de overlay; `tools/leer_log.py` filtra el log).
- **E/S**: apertura por sector (`sce_lbn`) y `sceIoGetstat` con LBA;
  `StartThread` copia `argp` a la pila del hilo; `sceDisplayGetVcount` sin
  bloquear; AAudio ya no aborta si sigue en `STARTING` tras 5 s.
- **Submodulo `third_party/PSPRecomp`**: fijado a `72e0642` (rama
  `pes6-integrado`): dispatcher de overlays por `(overlay_id, pc)` y hook previo
  a cada import (biblioteca y NID) para trazar llamadas HLE. Los cambios al
  framework deben seguir siendo genericos.
- **Oraculo PPSSPP**: `tools/oraculo_trazas.sh` y `tools/comparar_trazas.py`
  comparan trazas del port con PPSSPPHeadless.
- **CI `android`**: cache de objetos AOT por hash del corpus (los builds
  posteriores solo recompilan el host), un release por build (`app-v1.0.<run>`, sin borrar los anteriores) y, un push
  nuevo vuelve a **cancelar el build en curso** (se probo dejarlo terminar y se
  revirtio: un build obsoleto solo retrasa el siguiente). Un run (`128c92f`) fallo en el enlace por un submodulo sin el
  hook (`set_runtime_pre_import_hook`); se corrigio en `2bce371`.
- **Icono**: aro dorado simetrico, generado por `tools/generar_icono.py` desde
  `tools/icono_fuente.png` (el medallon va dentro de la zona segura de 66/108).


## Aprendido el 2026-12-07 (tarde): overlays, GE y pruebas

- **Overlays MWo3**: cabecera de 0x80 B; el texto real empieza en `load+0x80`
  (no `+0x40`). `tools/extraer_overlays.py` y las semillas
  (`tools/semillas_desde_overlays.py`, `analysis/pes6_semillas_auto.csv`, 8543)
  lo usan asi. Un destino sin registrar en el AOT corrompe el estado en
  silencio: la solucion son semillas, no parches.
- **Android necesita el hook de llamadas encadenadas**
  (`set_runtime_pre_chained_call_hook` -> `pes6_hook_overlay_mount`), igual que
  el host nativo; sin el, `No recompiled function registered at 0x08D18E68`.
- **Lecturas fuera de RAM**: PPSSPP devuelve 0; el host hace lo mismo con
  `GuestMemory::tolerate_invalid` (submodulo `e4515cc`).
- **GE finish callback**: el 4o argumento de `sceGeListEnQueue` es un
  `PspGeListArgs*`, no el argumento del callback. Pasarlo hacia que el callback
  hiciera `jalr` a basura al pulsar un boton (`Unsupported Allegrex instruction
  0x00000000 at 0x089D62E8`). Ahora siempre se usa el `finish_arg` de
  `sceGeSetCallback` (`ge_hle.cpp`).
- **Por que no se vio en pruebas**: el host nativo no tenia entrada. Ahora
  `PES6_PAD_MASK` (hex, ej. 4000 = Cruz), `PES6_PAD_START_MS`,
  `PES6_PAD_PERIOD_MS` y `PES6_PAD_HOLD_MS` simulan pulsaciones en
  `pes6_native`. Regla: toda prueba local debe correrse tambien con entrada.
- **Carpeta de la app**: `PES6Recomp/` en la raiz del almacenamiento con
  `assets/` y `logs/` (`PES6Recomp_log.txt`, `pes6.log`, `pes6_app.log`);
  requiere acceso a todos los archivos (API >= 30). Respaldo: `filesDir`.
- **CI**: `android.yml` solo se dispara con cambios en `android/**` y
  `src/ge/ge_vulkan|ge_present`; un cambio solo en `profiles/pes6/host/*.cpp` no
  lo lanza: usar `gh workflow run android.yml`. Los commits solo de
  documentacion llevan `[skip ci]`.
- **Pendiente decidido**: probar la version Android de verdad compilando
  x86_64 y ejecutandola en un emulador Android con KVM en GitHub Actions
  (toque en pantalla, capturas y logs sin usar el movil). Aun no implementado.

## Emulador Android en CI (2026-12-07)

- `emulador.yml` (repo CI publico, `workflow_dispatch`): compila el APK **x86_64**
  (`PES6_ABI=x86_64`), baja la ISO (token con acceso a `Yotakon/PES-PSP`,
  release `material-C`, o release `datos-iso` del privado), extrae
  `0_sound/0_text/e_text/over/pes6.pmf`, arranca un emulador API 34 con KVM,
  copia los datos a `/sdcard/PES6Recomp/assets` y aplica un guion de botones
  (`/sdcard/PES6Recomp/pad_script.txt`, lineas `ms mascara_hex`; entrada `guion`
  separada por `;`). `tools/emu_prueba.sh` imprime hitos del log y capturas
  (estadisticas + ASCII) en el log del job: los artefactos no se pueden bajar
  desde esta sesion (proxy).
- Resultado: con Start (0x8) y Cruz (0x4000) el juego carga `bootset`,
  `defaultdataset` y `memorycard` sin parada. La pantalla muestra el recuadro del
  menu de idioma sin texto ni bordes y **no cambia**: el GE no dibuja texturas
  (ni T16/T32/DXT ni CLUT) y el resto del menu sale plano. Bloqueo actual para
  ver «pulsa start»: renderizado de texturas en `ge_raster`/Vulkan.
- Referencia PPSSPP a los 15 s: menu de idioma con 5 opciones (English...).

# Hallazgos — PES 6 PSP (ULES00476)

Datos medidos sobre la copia PAL europea (`ULES00476`). No se incluye código del
juego en el repositorio.

## EBOOT.BIN

- Contenedor `~PSP` (1.915.264 B), descifrado con `tools/descifrar_eboot.sh`
  (pspdecrypt, tag `C0CB167C`, tipo 1) → ELF32 little-endian válido de 1.914.920 B.
- Cabecera: `entry = 0x089943DC`, 38 program headers, 86 section headers,
  `e_flags = 0x10A23001`. Sin `.symtab` (stripped). Las secciones `.rel.*` están
  vacías: el binario viene ya reubicado.
- `.text` = 1.657.356 B en `0x08804000` (hasta `0x08998B9C`).
- `.data` = 246.080 B en `0x08999F30`.
- `.bss` = 0 (el espacio lo reserva el cargador).
- `.sceStub.text` = 1.832 B y `.lib.stub` = 560 B (28 entradas de 20 B).
- Prologos `addiu sp,sp,-N` en `.text`: **3.930** (cota inferior de funciones;
  el análisis real de `jal`/tablas subirá la cifra).

## Funciones (fase 1)

`tools/funciones.py` descubre **6.369 funciones** y cubre **1.221.264 B de
1.657.356 (73,7%)** de `.text`, en 3,7 s. Origen de las semillas: `jal` 4.038,
punteros en datos 2.167, `lui`+`addiu` 163, entry 1. El 26,3% restante son
tablas de salto, literales y código alcanzado solo por registro; se resolverá
al modelar los `jr` con tabla.

El entry `0x089943DC` empieza con `addiu sp,sp,-0x10` (`27BDFFF0`) y el
cargador C++ (`src/loader`, `loader_test`) deja la imagen en el mapa real:
`.text` en `0x08804000`, segmento `filesz 1.908.848`, `memsz 21.004.288`.

## Overlays (direcciones de carga que declara el propio ELF)

Se cargan desde `0_text.afs` y se reubican en estos rangos:

| Dirección | Overlays |
| --- | --- |
| `0x08AA6000` | `memorycard.ovl`, `gameanime2_dummy.ovl` |
| `0x08C16000` | `leagueWork.ovl`, `netlib.ovl`, `training_explanation.ovl`, `training_challenge.ovl`, `training_situation.ovl` |
| `0x08CD5800` | `select1.ovl`, `formation.ovl` |
| `0x08D17800` | `enter.ovl`, `title.ovl`, `bootset.ovl`, `result.ovl`, `ending.ovl`, `training_free.ovl`, `mc_conv.ovl` |
| `0x08D4E800` | `game.ovl`, `league_common.ovl`, `select.ovl`, `defaultdataset.ovl`, `lobby.ovl` |
| `0x08E9B800` | `leaguecup.ovl`, `masterleague.ovl`, `connect.ovl` |
| `0x08F1A000` | `edit.ovl`, `https.ovl` |
| `0x090CB800` | `training_common.ovl`, `realcondition{,E,F,G,I,S}.ovl` |
| `0x090FD800` | `ime.ovl`, `area4_dummy` |
| `0x09116800` | `dlheaparea.ovl` |
| `0x09C0B800` | `filelist.ovl` |

Nota: varios overlays comparten dirección porque nunca coexisten; el dispatcher
debe resolver por nombre/id de AFS, no por dirección.

## Imports (HLE a implementar): 28 módulos, 229 NID

| Módulo | NID | Módulo | NID |
| --- | --- | --- | --- |
| ThreadManForUser | 31 | sceMpeg | 24 |
| sceSasCore | 21 | sceUtility | 17 |
| IoFileMgrForUser | 17 | sceGe_user | 11 |
| sceAtrac3plus | 10 | sceAudio | 9 |
| sceUmdUser | 9 | UtilsForUser | 9 |
| sceNetAdhocMatching | 9 | sceDisplay | 8 |
| sceNetAdhocctl | 7 | SysMemUserForUser | 6 |
| sceNetAdhoc | 6 | ModuleMgrForUser | 5 |
| sceSuspendForUser | 5 | sceUsb | 4 |
| sceNet | 4 | sceCtrl | 3 |
| InterruptManager | 3 | StdioForUser | 3 |
| Kernel_Library | 2 | LoadExecForUser | 2 |
| sceRtc | 1 | scePower | 1 |
| sceDmac | 1 | sceWlanDrv | 1 |

Lista completa de NID: `tools/elf_info.py <elf> --imports`.

## Consecuencias para el port

- Al no haber `.symtab`, la detección de funciones es propia: `jal` directos,
  punteros en `.data`, constantes `lui/addiu` y prologos.
- 229 imports es una superficie HLE manejable y muy concentrada en
  `ThreadManForUser` + `IoFileMgrForUser` + GE/audio.
- `sceMpeg` (24) + `sceAtrac3plus` (10) + `sceSasCore` (21) confirman que hay
  vídeo y audio ATRAC3+ que reimplementar.
- `sceNetAdhoc*` y `sceWlanDrv` (26 NID) son solo para el modo Wireless: se
  pueden dejar como stubs en la primera fase.

## Analisis con PSPRecomp (fase 2)

`psp_analyze` (framework `cd5dad6`, base `f6e7d415`) sobre el mismo ELF:

- `entry_relative` y `entry_runtime` coinciden: `0x089943DC` (el binario ya esta
  reubicado; `load_base 0x08804000`).
- Relocalizaciones aplicadas: **0** (`total 0`, sin secciones `.rel`).
- Segmentos: el primero `filesz 1.908.848`, `memsz 21.004.288`; los 37 huecos de
  overlays aparecen como segmentos de `memsz` reservado.
- Funciones analizadas: **5.738** (frente a las 6.369 heuristicas de
  `tools/funciones.py`; la diferencia son destinos alcanzados solo por registro
  que el analizador del framework descarta hasta resolver el `jr`).
- Sitios de llamada indirecta: **435**.
- Imports: **229**, con nombre resuelto por su `NidRegistry` (los 28 modulos).

## Coste de compilacion del corpus

20 lotes de 300 funciones, 61 MB de C++:

| Optimizacion | Tiempo por lote (300 fn) | Total 20 lotes |
| --- | --- | --- |
| `-O0` | 28 s | ~10 min |
| `-O1` | 6 min 36 s | ~2 h 15 min |

En el telefono se usa `-O0`, `-j1`, `nice -n 19` y `taskset -c 0-3`; el pico de
CPU es lo que reiniciaba OpenCode. La generacion por lotes tarda 9,4 s en total
(0,06 s por lote de 200-300 funciones en modo manual).

## Filtrado del corpus (fase 2)

`psp_analyze` propone 5.738 funciones, pero **1.317 están fuera de `.text`**
(hasta `0x089D6068`): son punteros de datos materializados que el analizador
marca como código. `.text` termina en **`0x08998A0C`** (no en `0x08998B9C`; los
primeros 50 stubs de import son `jr $ra` de 8 B y no son funciones). De las
4.421 que caen dentro, solo una usa instrucciones no soportadas (VFPU pendiente
en `sub_08990150`).

`tools/filtrar_funciones.py` deja **4.420 funciones** listas para AOT. Sin ese
filtro, una "función" de datos en `0x089A5A44` genera un `switch` de 375 bloques
que rompe el lowers (usa `local_pc` en la variante sin `local_pc` declarado).
Con el filtro, el corpus son 15 lotes de 300 (40 MB de C++), 6,8 s de generación.

## Cadena AOT: dos fallos corregidos (2026-12-04)

La primera compilación real del corpus descubrió dos fallos que impedían
enlazar y que truncaban el código:

1. **Instrucciones leídas como bytes.** `psp_recomp` en modo manual espera
   `nombre,address,size(hex)`, pero el CSV de `psp_analyze` trae
   `instructions`. Pasar `"60"` se interpretaba como `0x60` B (24 instrucciones)
   en vez de 240 B. Antes del arreglo: 4.219 de 4.470 funciones truncadas y
   139.807 de 261.845 instrucciones generadas (53,4 %). Arreglo:
   `tools/preparar_csv_aot.py` convierte `instructions * 4` a `size` y
   `generar_aot.sh` lo usa siempre.
2. **Registro duplicado.** Cada unidad de `psp_recomp` define su propio
   `register_generated_functions` y copia los 229 wrappers de imports. Con 15
   unidades y el `generated_registry.cpp` propio, el enlace falla con
   `duplicate symbol: psprecomp::register_generated_functions(...)`. Arreglo:
   `tools/limpiar_unidad_aot.py` elimina esos bloques de cada `part_NNNN.cpp`.

Tras los arreglos el corpus tiene **4.420 funciones, 261.795 instrucciones y
1.047.180 B** (63,2 % de `.text`). Quedan **1.109 prólogos en huecos** (funciones
alcanzadas por tabla de salto) y destinos de `jal` en overlays; el detalle y el
plan están en [ESTADO.md](ESTADO.md).

## Overlays: `over.afs` y formato `MWo3` (2026-12-04)

Los overlays no viajan en `0_text.afs`: la ISO PSP trae
`PSP_GAME/USRDIR/over.afs` (9.666.560 B). El contenedor no es un AFS estándar:
los primeros **0x120 B son 36 pares `(bloque, n_bloques)`** de 8 B en unidades
de **0x800 B** (`file_off = bloque * 0x800`); 36·8 = 288 B, que el juego lee
como un bloque de 2048 B. Ese bloque de índice no contiene `MWo3`. A partir de
ahí cada módulo empieza por `MWo3` (el primero en `0x8000`):

| offset | tam | campo |
| --- | ---: | --- |
| 0x00 | 4 | `MWo3` |
| 0x04 | 4 | id (1..0x25; 0x23 = `area4_dummy`, sin payload) |
| 0x08 | 4 | dirección de carga (`0x08800000`-`0x0A000000`) |
| 0x0C | 4 | tamaño de texto |
| 0x10 | 4 | tamaño de datos |
| 0x14 | 4 | bss/reserva extra (no se guarda en el fichero) |
| 0x18 | 4 | fin = carga + 0x40 + texto + datos |
| 0x1C | 4 | fin (duplicado) |
| 0x20 | 0x40 | nombre ASCII (`game.ovl`) |
| 0x60 | 0x20 | ceros |
| 0x80 | ... | `text[text_size]` y después `data[data_size]` |

El juego abre `over.afs`, lee el bloque de índice de 2048 B y después lee cada
módulo bajo demanda en `bloque * 0x800`. El HLE construye el índice al abrir
(las 36 cabeceras) y llama a `registrar_overlay_aot` cuando una lectura solapa
`[off, off+0x100)`; por eso el `[ovl]` sale al montar el módulo, no con la
lectura de 2048 B. En la traza de arranque no hay ninguna lectura de módulo: el
juego se queda en el bucle de presentación esperando entrada.

El gestor de módulos propio del juego está en `0x08879A18` (init, tablas en
`0x08A07DF4`/`0x08A07DFC`), instala desde buffer en `0x08879D74`
(`a0`=índice, `a1`=buffer con `MWo3`) y monta en `0x0887A17C` (`a0`=base ya
copiada). El HLE engancha la lectura y, con `PES6_OVL_MOUNT_HOOK`, también
`0x08879D74`/`0x0887A17C` por pre-dispatch/pre-chained; así el registro no
depende de que el juego pida la escena ni de que la lectura empiece en la
cabecera.

En RAM el texto se copia en `load` y los datos en `load + text + 0x40`: el
hueco de 0x40 B lo rellena el cargador y los `lui/addiu` de los propios
overlays apuntan a esa dirección. Los ELF sintéticos marcan `.text` como R|X (5)
y `.data` como R|W (6); con `.data` ejecutable (7), `psp_recomp --auto` generaba
funciones dentro de los datos. Los módulos comparten ventanas (p. ej.
`game.ovl`, `select.ovl` y `lobby.ovl` cargan en `0x08D4E800`), así que el mapa
de funciones y el futuro dispatch deben ir por `(overlay, pc)`, no por PC.

Datos medidos con `tools/extraer_overlays.py` (36 módulos reales + el dummy
declarado por el EBOOT):

- 23 módulos con código y 13 de datos/heap (`dlheaparea` reserva 11.487.232 B
  de bss, `gameanime2_dummy` 1.505.280, `leagueWork` 782.848).
- Texto 7.060.412 B (1.765.103 instrucciones), datos 1.704.388 B, bss
  15.724.928 B.
- 34.980 funciones heurísticas, 1.616.866 instrucciones cubiertas (91,6 %).
  `game.ovl` es el mayor: 3.450.424 B de texto y 12.011 funciones.
- `jal` dentro de funciones: 124.228 de 131.060 en todo el texto (el resto son
  datos/tablas): 60.891 locales, 48.937 al ELF principal, 270 a stubs de
  import, 14.110 al texto de otro overlay y 20 fuera.
- El EBOOT tiene **834 destinos `jal` únicos fuera de `.text`/stubs** (454 se
  llaman desde el corpus AOT actual); 832 caen en texto de overlay, 2 en el
  hueco/datos, y 387 coinciden con una función descubierta (238 desde AOT).
- Corrección: los 435 que citaba `ESTADO.md` son los `indirect_call_sites` de
  `psp_analyze`, no destinos `jal`.

`analysis/ovl/resumen.md` tiene la tabla por módulo, `funciones.csv` el mapa
completo y `main_a_ovl.csv` los 834 destinos con sus overlays candidatos.
`analysis/ovl/elf/<nombre>.elf` se puede pasar directamente a `psp_analyze` o
`psp_recomp`; los bytes extraídos quedan en `raw/` (ignorados por git).
Validado con `psp_analyze` (`game.elf`: 9.095 funciones automáticas) y con
`psp_recomp` (3 funciones de `bootset.ovl` generadas), así que los ELF
sintéticos sirven para la cadena AOT sin cambios.

AOT: los **23 módulos de código** se generan en
`profiles/pes6/overlays/generated/` (ignorado por git). `game.ovl` usa 540
semillas del EBOOT y produce 27 unidades / 610.639 instrucciones; el resto usa
el mapa heurístico completo (34.980 semillas en total). `psp_recomp` omite
`local_pc`/`entry_id` en unidades sin tabla de entradas y el post-proceso los
declara. El HLE de ficheros detecta la cabecera `MWo3` en
`sceIoRead`/`sceIoReadAsync` y llama a `registrar_overlay_aot`; probado con el
`over.afs` real (lectura en `0x8000` → `bootset.ovl`, 1.089 funciones).

## Lower VFPU4 g1 op 28-31 y `break` (2026-12-04)

`sub_08990150` usa `vi2uc.q` (`0xD03C8080`) en `0x08990164`. El grupo VFPU4 g1
tenía mapeados 0-27 pero no 28-31, así que `psp_analyze` marcaba la función como
no soportada y el corpus AOT la descartaba.

- Decoder: op 28-31 -> `Vi2x` (`vi2uc`, `vi2c`, `vi2us`, `vi2s`).
- Runtime: `execute_vfpu_vi2x()` reproduce el truncado de bits de PPSSPP, no una
  conversión numérica: `vi2uc` desplaza 23 bits (negativos a 0), `vi2c` toma el
  byte alto, `vi2us`/`vi2s` empaquetan dos lanes por palabra y reducen `.q`/`.t`
  a `.p`.
- `break` (`0x000001CD`) se baja como no-op de depuración; eran las 24 únicas
  instrucciones no soportadas que quedaban en `.text`.
- Tests sintéticos cubren decode, empaquetado (incluido `-1.0` y prefijos) y el
  código generado. Con el decoder corregido, `psp_analyze` ya no descarta
  `sub_08990150`: el corpus base pasa a **4.421 funciones / 261.803
  instrucciones** y el merge con verificados a **4.654 / 274.616**.


## Mapa de RAM del guest y heap del HLE (2026-12-04)

El `PT_LOAD` del ELF descifrado reserva `memsz = 0x1408000` desde `0x08804000`,
es decir **la imagen termina en `0x09C0C000`**. El HLE de arranque tenía
`g_heap_next = 0x09C00000`, así que la primera `sceKernelAllocPartitionMemory`
devolvía una dirección dentro del `.bss` reservado del juego (48 KB de solape) y
cualquier escritura del guest ahí corrompía el heap real.

Reparto acordado (RAM de 32 MB, `0x08800000-0x0A000000`):

| Rango | Uso |
| --- | --- |
| `0x08804000-0x09C0C000` | imagen del ELF (`filesz 0x1D2070`, `memsz 0x1408000`) |
| `0x09C10000-0x09F00000` | heap HLE (crece hacia arriba, ~2,94 MB) |
| `0x09F00000-0x0A000000` | stacks de hilos (main `0x09FFFFC0`, 128 KB por hilo) y `k0`/`k1` (`0x09FFF000`, `0x09FFF400`) |

Primer dato del runtime (run de 300.000 despachos): el boot pide
`sceKernelAllocPartitionMemory` de **2.404.352 B** y el primer reparto (tope
0x09D80000) lo rechazaba; el juego usaba el `0` devuelto y moría con
`Guest memory access outside PSP RAM/EDRAM at 0x00000000` en `sub_08979A80`.
Por eso el heap empieza en `0x09C10000` (fin real de la imagen + margen) y los
stacks se mueven al tramo alto de 1 MB.

Reglas aplicadas en `hle_core.cpp`:

- `alloc type=2` (dirección fija) se rechaza con `0` si la dirección o su rango
  caen fuera de `0x08800000-0x0A000000` o pisan `0x08804000-0x09C0C000`.
- Las asignaciones por defecto fallan con `0` y log si superan `0x09F00000`.
- `sceKernelStartThread` encola en vez de guardar una sola ranura: el boot
  arranca varios hilos seguidos y antes se perdían todos menos el último. Cola
  de 16, con contador de descartes que `main` imprime al final.

## `--auto`: pico de memoria del analisis global (2026-12-05)

`psp_recomp <ELF> --auto <dir>` guardaba un `FunctionAnalysis` completo (con su
`set` de etiquetas) por cada semilla y lo retenia hasta el final. Con ~5.700
semillas y funciones que agotan el limite de 131.072 instrucciones, el proceso
llegaba a **6,25 GB de RSS** en bionic y reiniciaba Termux antes de terminar.

Arreglo en el fork `Yotakon/PSPRecomp` (rama `memoria-auto`):

- `analyze_program(..., keep_function_bodies=false)` en el camino `--auto`: solo
  acumula `covered_labels` y `covered_entry_labels`; el cuerpo se destruye en
  cada iteracion.
- En bionic, `mallopt(M_DECAY_TIME, 0)` al empezar y `mallopt(M_PURGE_ALL, 0)`
  cada 64 semillas y despues de emitir cada unidad (simbolo debil: en APIs sin
  `mallopt` no hace nada). Sin esto el asignador retiene la memoria liberada y
  el RSS no baja aunque el heap en uso sea pequeño.

Con 5.600 semillas el heap en uso medido con `mallinfo2()` es **60 MB** y ~295k
etiquetas. Para reducir el texto temporal por unidad, la app usa
`unit_span=0x4000` (16 KB) en vez de `0x20000`.

### Analisis lineal para `--auto` (2026-12-05)

El analisis profundo por semilla sigue siendo el que usa `psp_analyze` y el
corpus manual (limites de funcion, grafo de llamadas, sitios indirectos,
`truncated`/`unsupported`). Para `--auto` era coste puro: reanalizaba el
programa entero por cada una de las 5.738 semillas.

`analyze_program_linear` recorre una sola vez con una lista de trabajo global:
decodifica solo codigo alcanzable desde las semillas y marca como entrada todo
destino de salto/fallthrough/continuacion. Resultado medido con el ELF real:

| Unidad | Instrucciones | Entradas | Unidades | Corpus |
| --- | --- | --- | --- | --- |
| 16 KB (`0x4000`) | 296.456 | 73.206 | 117 | 37 MB |
| 8 KB (`0x2000`) | 296.456 | 73.267 | 233 | 37 MB |

El codigo emitido es el mismo; solo cambia el troceado. La generacion tarda
~9 min en el telefono con 4 nucleos. `generated_unit_0000.cpp` compila con
`clang++ -std=c++20 -O0` (objeto de 570 KB) y el corpus completo enlaza
`pes6_native` en CI. El corpus
manual no cambia: su CSV, extents, resume stubs y ciclo de fallos siguen usando
el analisis profundo.

## GE fase G0: interfaz medida y volcado de listas (2026-12-05)

Antes de escribir ningun backend se mide que usa PES 6 del GE. Ver
`docs/GE_PROVENANCE.md` para la regla de licencias (MIT, pspsdk BSD como fuente
de NID, PPSSPP solo como oraculo).

- PES 6 importa **11 NID de `sceGe_user`**: EDRAM get size/addr, `ListEnQueue`,
  `ListEnQueueHead`, `ListUpdateStallAddr`, `ListSync`, `DrawSync`, `Break`,
  `Continue`, `SetCallback` y `UnsetCallback`. No usa `ListDeQueue`, `GetCmd`,
  `GetMtx`, `Save/RestoreContext`, `GetStack` ni `EdramSetAddrTranslation`.
- `src/ge/ge_list.*` recorre palabras y clasifica (ceros, punteros a RAM
  `0x088..`, punteros a VRAM `0x040..`, histograma del byte alto). No asume
  longitudes de comando: la tabla saldra del histograma real.
- `profiles/pes6/host/ge_hle.cpp` implementa los 11 NID, vuelca cada lista si
  `PES6_GE_DUMP=dir` y registra con `PES6_GE_LOG`/`PES6_GE_WORDS`.
- Longitud de lista: si `stall` cae dentro de `[list, list+64 KB)` se usa
  `stall-list` (el juego suele pasar el final); si no, 16 KB y se recorta hasta
  que el rango sea legible.
- Herramientas: `tools/ge_hist.py` (histograma y totales) y
  `tools/ge_list_test.cpp` (target `ge_list_test` + `ctest`). Probadas con
  listas sinteticas; falta la lista real, que llega cuando el boot alcance GE o
  los overlays.

## GE: puntero nulo del buffer de comandos (2026-12-05)

Sintoma: `Guest memory access outside PSP RAM/EDRAM at 0x00000008` en
`sub_08985034` (escritor de comandos), con `a0=0x00088000` (offset real dentro
de EDRAM, no un puntero).

Cadena medida con `PSPRECOMP_WATCH_WRITE=0x08AA2E2C PSPRECOMP_WATCH_WRITE_SIZE=0x2D8`:

- El contexto grafico del juego vive en **`0x08AA2E5C`** (zona reservada del ELF,
  cero al cargar). Lo inicializa `sub_08987490`, llamado desde `0x08983D74`.
- `+0x0C` = indice de buffer actual (init `-1`); `+0x48` = buffer de comandos
  actual (init 0); `+0x4C` = 4 buffers; `+0x144` = tabla de indices.
- Secuencia real: init escribe `+0x48=0`; el asignador lo pone a `0x08AA30A0`
  (slot 2); tras encolar la primera lista, el camino de "sin buffer libre" de
  `0x08984228` deja `+0x0C=-1` y `+0x48=0`; el llamador ignora el error y el
  siguiente `sw` en `0x08985034` revienta en `+8`.

Causa: el juego recicla esos buffers con los callbacks del GE
(`sceGeSetCallback`), y el HLE anterior devolvia un id falso sin invocarlos.
Ahora se lee `PspGeCallbackData` (signal/finish) y el finish se dispara al
`sceGeListSync`/`sceGeDrawSync` que observa el juego. El nulo persiste: falta
que la tabla de indices quede en el estado que deja el GE real, que se puede
comparar con PPSSPP (dump de los 0x2D8 bytes de `0x08AA2E5C` justo tras el
`ListEnQueue`).

### Listas reales capturadas (G0)

Con `PES6_GE_DUMP=build/ge/lists` el boot deja dos listas:

| Lista | Palabras | Contenido |
| --- | --- | --- |
| `0x089AD3F8` | 222 (hasta `0x0C000000`) | inicializacion de estado: `0x01`, `0x02`, `0x10`, `0x12`-`0x21`, ... |
| `0x089D78C0` | 55 | textura `0xE2E3E4E5`, `0x36/0x53/0x5B/0x48/0x49`, `0x9C-0x9F` (vertices), `0x4C/0x4D` |

`stall=0` en ambas: el corte se hace en el terminador `0x0C000000`. El
histograma ya es representativo (`tools/ge_hist.py build/ge/lists`).

## GE: oraculo PPSSPP y mapa del pool (2026-12-05)

`tools/wsdbg_ppsspp.py` (cliente del depurador WebSocket, sin dependencias)
anade `ge-ctx`: lee los `0x460` bytes de `0x08AA2E5C` y decodifica

- `+0x00` flag de inicializacion, `+0x0C` cima de la pila de contextos,
  `+0x48` buffer de comandos actual;
- 4 entradas de `0xFC` bytes en `+0x4C`, cada una con su enlace en `+0xF8`.

Probado contra PPSSPPHeadless b912959 (`--debugger-run 1234 <iso>`): `info`,
`read` y `ge-ctx` responden. Falta la ISO de PES 6 en el dispositivo (solo esta
la de PES 2011), asi que la comparacion del contexto real queda pendiente:

```sh
~/pptest/PPSSPPHeadless-native/PPSSPPHeadless --debugger-run 1234 ruta/ULES00476.iso
tools/wsdbg_ppsspp.py 1234 ge-ctx --watch 30
```

El pool es una pila: `+0x0C` es la cima, cada entrada guarda en `+0xF8` el
indice siguiente o `-1`, y `+0x48` apunta a la entrada en uso. En nuestro boot
la init deja la pila vacia (`+0x0C=-1`, todos los enlaces `-1`), el juego empuja
una entrada (slot 2 = `0x08AA30A0`) y el siguiente pop falla, que es el camino
que anula `+0x48` antes del crash en `0x08985034`.

## GE: oraculo real y causa del puntero nulo (2026-12-05)

La ISO de PES 6 no estaba en el dispositivo; se descargo del release
`material-C` del repo PES-PSP (`ULES00476.iso`, 1.248.329.728 B). Con
`tools/oraculo_ge.sh ISO [puerto] [segundos]` se lanza PPSSPPHeadless
(`--debugger-run`) y se vuelca el contexto del GE con `wsdbg_ppsspp.py ge-ctx`.

Primera comparacion (estado de reposo del juego real): `flag=1`, `top=-1`,
`buffer=0x00000000`, enlaces `-1`; el slot 2 tiene `+4=0x489E3B40`,
`+8=0x489E3BC0`. **Coincide con nuestro runtime**: el nulo no venia de
inicializar mal el contexto.

La causa real es de flujo: `sub_08984DC0` (a0<5) salta por tabla en
`0x089AD7E4` a `0x08984DEC` — el caso que ejecuta `sceGeDrawSync` y el epilogo.
El generador no emite ese bloque, el PC se quedaba sin funcion, el modo
`skip-misses` devolvia a `$ra` y el juego seguia con el pool de buffers
incoherente; el siguiente `pop` fallaba, ponia `+0x48=0` y el escritor
`0x08985034` reventaba en `+8`.

Con `0x08984DEC` registrado como funcion nativa (DrawSync + `lw ra,0(sp)`,
`sp+=16`, `pc=ra`) el boot deja de caer y llega al limite de despachos, creando
mas hilos (`0x0882CE60`, `0x0882CE14`). Era un parche de una direccion.

### Codegen de tablas de salto (2026-12-05)

El bloque **si** lo emite el generador: `psp_recomp` recorre la funcion de
forma contigua y crea la etiqueta `L_08984DEC` con su `case` en la tabla de
despacho de la unidad. Lo que faltaba era el **registro**: el registro unico
solo daba de alta los inicios de funcion, asi que el dispatcher no encontraba
nada al volver de un `jr` por tabla.

`tools/tablas_salto.py --tablas-csv` lista 1.255 filas (276 direcciones
unicas) de destinos dentro de funciones conocidas. Ahora:

- `tools/registro_aot.py --tablas` parsea los `part_*.cpp`, asocia cada
  `L_XXXXXXXX` a su `sub_XXXX_entry` y registra el destino en ese wrapper
  (`sub_08984DC0+0x2C`). Con el corpus merge da de alta 271 destinos (los
  otros 5 ya eran inicios de funcion); con el corpus acumulado completo, 263
  (13 ya eran inicios). En ambos casos: 0 sin etiqueta.
- `tools/preparar_csv_aot.py --extra` extiende la funcion contenedora cuando
  el destino cae tras el ultimo `jr` (los 2 casos que no tenian etiqueta).
- `tools/resume_stubs.py` asigna cada salto/retorno al wrapper que realmente
  contiene el destino (un `blez` de una funcion caia en el bloque de la
  siguiente y se registraba en el wrapper equivocado: "invalid internal
  function entry" en `0x0897EA04`).
- El parche nativo de `ge_hle.cpp` se elimina: el caso `sceGeDrawSync` corre
  como AOT con el mismo resultado. Prueba de humo:
  `pes6_native --probar 0x08984DEC` -> `[count-pc] hits=1` y el bloque retorna
  a `0xDEADBEE0`.

### Herramientas

- `tools/tablas_salto.py`: resuelve `lui` + `addiu` encadenados
  (`v0 = a3 - 0x281c`, `a3 = lui 0x089b`), que antes no veia; y `--tablas-csv`
  lista los destinos de tabla que caen dentro de funciones ya conocidas
  (**1.255** filas / 276 direcciones con el corpus actual).
- `tools/wsdbg_ppsspp.py` + `tools/oraculo_ge.sh`: oraculo listo y probado
  contra PPSSPPHeadless b912959.

## GE: oraculo profundo con imagen y listas reales (2026-12-05)

`wsdbg_ppsspp.py` gana dos comandos y el oraculo ya produce evidencia visual:

- `screenshot --out PNG [--raw BIN]`: el depurador solo entrega buffers con la
  CPU detenida, asi que hace `cpu.stepInto`, pide `gpu.buffer.renderColor` con
  `type=base64`, decodifica (2 B/pixel en `A1B5G5R5_UNORM_PACK16`, 480x272) y
  reanuda con `cpu.resume`.
- `ge-lists DIR [--follow]`: vuelca `0x089AD3F8`, `0x089D78C0`, los buffers del
  contexto (`0x08AA2EA8 + k*0xFC`) y, con `--follow`, los destinos de los
  comandos `0x10-0x1F` (no cualquier puntero: los datos del juego estan llenos
  de punteros a cadenas).

Resultado con la ISO del release `material-C`: PPSSPP llega a la **seleccion de
idioma** (English/Francais/Deutsch/Italiano/Espanol) y el volcado lo confirma.
Datos:

- `0x089AD3F8`: 222 palabras, identicas a las nuestras (reset de estado con
  todos los opcodes, parametros a cero).
- `0x089D78C0`: 58 palabras en el juego real; empieza con `10080000 089D7988`
  (comando `0x10` con destino) y alterna estados (`0x36`, `0x9C`, `0x42`,
  `0x46`, `0xD6`, `0xE3`, `0x20`, `0x15`, `0xDE`, `0x1F`, `0xD3`, `0x12`,
  `0x04`), terminando en `0x0F`/`0x0C`.
- Sublista `0x089D7988`: 8 palabras (`D3000701 1280011C 10080000 019D78C8
  04060010 D3000000 0F000000 0C000000`).
- Los buffers del contexto llevan flotantes en coma fija binaria
  (`0x440CC000` = 562.0), no listas de comandos.

Pendiente de aclarar: en la sublista el destino del `0x10` es `0x019D78C8`,
distinto de la direccion legible `0x089D78C8`; hay que ver si es una forma
fisica/mascara del GE antes de implementar el decodificador.

## GE: decodificador y formato de lista confirmado (2026-12-05)

Con cuatro capturas (dos nuestras y dos del oraculo) se cierra la duda de la
longitud: **todos los comandos son una palabra** con el opcode en el byte alto y
un inmediato de 24 bits. Las cuatro listas se descomponen hasta `0x0C` sin
sobrar ni faltar palabras:

| Lista | Palabras | Comandos | Fin |
| --- | --- | --- | --- |
| reset (nuestra) | 222 | 221 | `0x0C` |
| boot (nuestra) | 55 | 54 | `0x0C` |
| `0x089D78C0` (oraculo) | 58 | 57 | `0x0C` |
| `0x089D7988` (oraculo) | 8 | 7 | `0x0C` |

Consecuencia: no hay comandos de longitud variable. El `0x10` que parecia una
llamada con direccion no lo es: en `0x089D78C0` la secuencia es
`0x10` inm `0x080000` y despues `0x08` inm `0x9D7988`, es decir el comando de
salto es `0x08` y su inmediato es la direccion de la sublista sin el byte alto
(`0x089D7988`). Los terminadores son `0x0C` (finish) y `0x0D` (end); `0x0F` es
`ret` y aparece antes del finish en las listas con sublista.

Herramientas nuevas:

- `src/ge/ge_decode.*` + `tools/ge_decode_test.cpp` (ctest): separa opcode e
  inmediato, cuenta por opcode y exige consumir exactamente la lista.
- `tools/diff_frames.py`: compara el frame del port con el del oraculo
  (tolerancia, fraccion maxima y PNG de diferencias).

## GE: traza por lista y diff con el oraculo (2026-12-05)

- `PES6_GE_TRACE=N` en `ge_hle` decodifica cada lista encolada e imprime los N
  primeros comandos con nombre e inmediato, mas el histograma JSON.
- `tools/ge_diff_lists.py A.bin B.bin` compara dos volcados por opcode: los que
  solo estan en un lado, los comunes con valor igual (constantes del juego) y
  los comunes con valor distinto (estado que cambia con la pantalla).
- Primera comparacion (boot nuestro vs menu del oraculo): `0x0F`, `0x12` y
  `0x15` coinciden; `0x08` cambia de destino (`0x9D797C` vs `0x9D7988`), lo que
  confirma que es el salto; `0x48`/`0x49` llevan flotantes de 24 bits
  (`0x3F8000` = 1.0f). Detalle y tabla de opcodes en `docs/GE_OPCODES.md`.

## GE: esqueleto Vulkan offscreen validado (2026-12-05)

Se anade `src/ge/ge_vulkan.*` (instancia, dispositivo, cola, imagen de color,
render pass, pipeline con shaders SPIR-V embebidos, sampler, subida de textura,
copia de vuelta y lectura) y `tools/ge_vk_smoke.cpp`. En Termux no hay swapchain
sin ventana, asi que el backend trabaja **offscreen** y devuelve RGBA; la
swapchain se anadira en el APK sobre la misma clase.

Validacion de ida y vuelta (`tools/vk_roundtrip.py`): PNG -> textura -> quad a
pantalla completa -> framebuffer -> PNG, comparado con `diff_frames.py`:

| Tamano | Resultado |
| --- | --- |
| 480x272 (pantalla de idioma del oraculo) | **0 pixeles distintos** |
| 512x272 (framebuffer con margen) | **0 pixeles distintos** |

Requisitos de entorno: paquete `vulkan-headers` (solo estaba el loader) y
`glslangValidator` para compilar los shaders; CMake embebe el SPIR-V con
`tools/spirv_embed.py`.

`tools/ge_freq.py` mide la frecuencia de opcodes por lista. Con las 5 listas
capturadas (560 comandos) el reparto es plano —`cmd_00` 5,9 %, `cmd_01` 2,5 %,
`cmd_10` 1,4 %— porque son listas de **estado**, no de dibujo: el orden por
frecuencia (clear, rects, texturas) habra que sacarlo de las listas de frame
que aparezcan cuando el juego dibuje con los overlays ya compilados.

## GE: formatos, rectangulos y semantica medida (2026-12-05)

- `src/ge/ge_formats.*`: decodificacion 565/5551/4444/8888, texturas indexadas
  CLUT4/CLUT8 y swizzle por bloques de 8x8 (cuatro baldosas 4x4). Tests
  sinteticos en `ge_formats_test`: canales, alfa de 5551, biyeccion del swizzle
  en 8x8, textura 565 alterna y CLUT4.
- Backend Vulkan: segundo pipeline de **rectangulos opacos** con color por
  vertice (`VulkanOffscreen::draw_rects`), validado por `ge_vk_rects` leyendo
  pixeles (rojo/verde/azul y fondo exactos).
- Semantica deducida del codigo generado (detalle en `docs/GE_OPCODES.md`):
  `0xE2-0xE5` son colores RGBA4444 compuestos con cuatro campos de 4 bits;
  `0x9C/0x9D` llevan una direccion de 28 bits en dos palabras; `0x9E/0x9F`
  llevan direccion en unidades de 256 B y tamano (con `0x88000`/`0x200` da
  `0x08800000`/512); `0xD2`/`0xD3` son registros de modo; `0x12` es la constante
  `0x80011C`.
- `ge_decode` nombra ya esos opcodes, asi que `PES6_GE_TRACE` imprime
  `call`, `color0`, `addr_lo24`, etc.
- `ctest`: 4/4 (lista, decodificador, formatos y rectangulos Vulkan).

## GE: swapchain headless y present del framebuffer (2026-12-06)

- `VulkanOffscreen(width, height, present=true)` crea una **swapchain headless**
  con `VK_EXT_headless_surface` (lavapipe la soporta) y presenta con blit desde
  la imagen offscreen. `has_swapchain()` y `present()` exponen el estado.
- `src/ge/ge_present.*`: `Presenter` convierte la VRAM del guest
  (565/5551/4444/8888, con stride arbitrario) a RGBA8 512x272, la sube al
  backend y la presenta. `sceDisplaySetFrameBuf` ya guarda direccion, stride y
  formato (`pes6_ge_set_framebuffer`).
- Conexion al bucle: `main.cpp` crea el Presenter con `PES6_PRESENT=1` y usa el
  heartbeat del runtime para presentar cada 250.000 despachos; con
  `PES6_FRAME_OUT=frame.ppm` deja ademas cada frame en disco.
- `pes6_native` incluye ahora `ge_decode`, `ge_formats`, `ge_vulkan` y
  `ge_present`, con los shaders embebidos y enlace a libvulkan (definido
  `PES6_HAVE_VULKAN` cuando estan disponibles).
- Tests: `ge_vk_present` (3 frames presentados por swapchain headless) y
  `ge_present_test` (VRAM 5551 sintetica -> RGBA -> swapchain, colores
  correctos). `ctest` 6/6.

## GE: catalogo de opcodes medido (2026-12-06)

- `src/ge/ge_opcodes.*`: tabla unica opcode -> nombre, tamano y papel
  (Control/Address/Color/Float/State/Data/Unknown), con la evidencia al lado.
  `ge_decode` ya toma los nombres de ahi.
- `tools/ge_opcodes.py`: estadisticas por opcode sobre los volcados (veces,
  valores, rango, float de 24 bits) y `--check` de estructura.
- Medido: 223 opcodes, todos de una palabra; floats en `0x48`, `0x49`, `0x5B`;
  `0x08` solo con inmediatos de direccion; 201 de los 222 opcodes del reset
  siguen sin papel (tamano confirmado).
- `ge_opcodes_test` valida las entradas conocidas y comprueba sobre listas
  reales que todos los tamanos son 1. `ctest` 7/7.

## GE paso 2: raster CPU y flujo real de la lista (2026-12-06)

Objetivo: que el PPM deje de ser negro rasterizando en CPU los triangulos
planos de las listas GE sobre la VRAM del guest, sin texturas, blending ni
depth. Codigo: `src/ge/ge_raster.*`, enganchado en
`profiles/pes6/host/ge_hle.cpp` tras aplicar el estado.

### Flujo real medido (corrige la hipotesis anterior)

La lista de dibujo del boot es `0x089D78C0` (58 palabras). No es una lista
lineal con los vertices al final: es una cabecera que salta a una sublista.

```
0x089D78C0: 10080000 089D7988   ; BASE + JUMP a 0x089D7988
0x089D78C8: <16 vertices x 12 B = 192 B, hasta 0x089D7987>
0x089D7988: D3000701 1280011C 10080000 019D78C8 04060010 D3000000 0F000000 0C000000
```

Hechos:

- **`0x08` es JUMP, no CALL**; `0x0A` es CALL, `0x0B` RET, `0x0C` END,
  `0x0F` FINISH. Evidencia: la lista salta por encima del bloque de datos y la
  sublista termina en `0F`/`0C`, sin retorno. `ge_state.cpp` sigue etiquetando
  `0x08` como call y `0x0F` como ret (pendiente de corregir; el raster usa el
  flujo real).
- **PRIM `0x04`**: bits 16-18 = tipo, bits 0-15 = numero de vertices.
  `0x04060010` = tipo **6** (rectangulos/sprites), **16** vertices. Con stride
  12 son 192 B, exactamente el hueco de datos entre la cabecera y la sublista.
  La hipotesis anterior de `ge_state` (tipo en `imm&7`, vertices en `imm>>16`)
  es la inversa y daba "tipo 0, 6 vertices".
- **VTYPE `0x12` = 0x0080011C**: bit 23 = through (coordenadas de pantalla),
  `tc_type`=0 (sin UV), `color_type`=7 (8888 por vertice), `position_type`=2
  (s16 XYZ). Layout: color u32 en +0, posicion s16 en +4/+6/+8, stride 12.
  Las posiciones son pixeles directos: los 16 vertices forman 8 rectangulos de
  64x272 que cubren 512x272 (el "clear" negro del juego).
- Tipos del GE: 0 puntos, 1 lineas, 2 tira de lineas, 3 triangulos, 4 tira de
  triangulos, 5 abanico, 6 rectangulos. El raster acepta ademas 0/1/2 como
  triangulos/tira/abanico (alias de la hipotesis inicial; no aparecen en PES 6).

### Raster y color

- `ge_raster_list` sigue JUMP/CALL/RET, resuelve VADDR como `0x08xxxxxx` o
  `0x04xxxxxx` segun donde sea legible, lee los vertices con un lector de
  memoria del `Runtime` (`ge_raster_set_memory_reader`) y escribe RGB5551 (mas
  565/4444/8888) en el framebuffer de `sceDisplaySetFrameBuf`, respetando
  stride y recorte 512x272.
- Color plano: primer `0xE2-0xE5` (RGBA4444) con alfa y RGB distintos de cero.
  Si la lista solo escribe colores transparentes (el clear negro), se usa una
  paleta de depuracion por triangulo para que el resultado sea visible;
  `PES6_GE_RASTER_DEBUG=0` la desactiva y `PES6_GE_RASTER_FLAT=RRGGBB` fija el
  color.
- Log: `PES6_GE_RASTER_LOG=1` imprime por lista
  `prims/verts/tris/pixels/jumps/debug_color/ended`; `PES6_GE_RASTER_TRACE=1`
  traza los comandos del flujo ejecutado.
- Medido con la lista real: **1 PRIM, 16 vertices, 16 triangulos, 139.264
  pixeles** (512x272) y **8 colores distintos** en el framebuffer. `--run
  3500000` termina con exit=0.

## GE paso 3: color real, texturas y limites del arranque (2026-12-06)

Objetivo: acercar el raster al color real del juego. Codigo:
`src/ge/ge_raster.*` y `src/ge/ge_formats.*` (el resto sigue igual).

### Registros del GE (corrige la hipotesis del paso 2)

- `0x9C-0x9F` son **FBP/FBW/ZBP/ZBW** (framebuffer y depth), no texturas. La
  tarea citaba ahi TBP/TBW; el hardware usa:
  - `0xA0-0xA7` TBP0-7 (puntero, 16 B alineado; bits 24-27 en TBW),
  - `0xA8-0xAF` TBW0-7 (bits 0-15 ancho en pixeles; bits 16-20 parte alta),
  - `0xB8-0xBF` TSIZE0-7 (log2 ancho en 0-3, log2 alto en 8-11),
  - `0xC2` TMODE (bit 0 = swizzle), `0xC3` TPSM, `0xC5` CMODE,
  - `0xB0/0xB1` CBP/CBPH (paleta), `0xC7` TWRAP (S bit 0, T bit 8).
- `0xE2-0xE5` son **DITH0-3** (matriz de dither), no colores de material. La
  heuristica que los decodificaba como RGBA4444 era incorrecta y se elimino.
- Orden real de canales (PSP): 565 `BBBBBGGGGGGRRRRR`, 5551
  `ABBBBBGGGGGRRRRR`, 4444 `AAAABBBBGGGGRRRR`, 8888 bytes RGBA. El
  `Presenter` usa ahora `decode_ge16/decode_ge32`; `decode16` (orden de canales
  antiguo) se elimino al corregir `convert_texture`.
- CMODE sigue a `sceGuClutMode`: formato en bits 0-1, shift en 2-6, mascara en
  8-15 y `csa` (inicio) en 16-20. El indice es
  `((raw >> shift) & mask) | (csa << 4)`, con tope 0x1FF (16 bits) o 0xFF
  (8888).
- Swizzle: bloques de **16 B x 8 filas** (para 16 bpp, 8x8 pixeles; para 8 bpp,
  16x8; para 4 bpp, 32x8). La formula de `swizzle_offset_bytes` coincide con la
  rotacion de 3 bits documentada por ps2dev y se probo contra ella.

### Vertex y texturas

- VTYPE: posicion s8/s16/float, UV u8/u16/float, color 565/5551/4444/8888,
  indices 8/16 bits por IADDR (`0x02`). En through las UV enteras son
  coordenadas de texel (no se dividen); sin through se normalizan y se aplican
  escala/offset (`0x48-0x4B`), pero **las matrices no se implementan**: se
  avisa una vez y se degrada a coordenadas de pantalla.
- Texturas soportadas: 565, 5551, 4444, 8888, CLUT4 y CLUT8, lineales o con
  swizzle. Muestreo por punto mas cercano; alfa 0 = transparente. T16/T32/DXT
  se registran como no soportadas y no se dibujan.
- Si un PRIM no tiene color de vertice ni textura valida no se escribe nada (no
  se inventa color). La paleta de 8 colores queda solo detras de
  `PES6_GE_RASTER_DEBUG=1`.
- Rendimiento: antes de copiar registros se escanea la lista; si no hay `0x04`
  ni saltos/llamadas se sale sin trabajo. La textura se decodifica una vez por
  lista y se cachea mientras no cambien sus registros.

### Medido en el arranque

- Listas: `0x089AD3F8` (222 palabras, reset de estado; 0 PRIM) y
  `0x089D78C0` (55 palabras). La segunda salta sobre los vertices y ejecuta
  `PRIM 0x04060002`: **tipo 6 (rectangulo), 2 vertices**, VTYPE through con
  color 8888 y posicion s16 (stride 12).
- Vertices reales: `(0,0)` y `(480,272)`, color **`0x00000000`** (alfa 0). No
  hay estado de textura (`tc_type=0`, TBP/TBW/TSIZE a cero): `tex=-1`.
- Resultado normal: `prims=1 verts=2 tris=2 pixels=0 textured=0
  colors=0/1 distinct=1 vcolor=00000000`. El rectangulo es un clear
  transparente; no se escribe nada y el PPM queda negro (no se rompe el
  frame). Con `PES6_GE_RASTER_DEBUG=1` si se pinta: `pixels=130560` (480x272),
  dos triangulos con dos colores de paleta y 32 px de margen derecho negros.
- El juego actual (con el audio ATRAC en curso de la sesion principal) se queda
  tras abrir `0_sound.afs` y no llega a `sceDisplaySetFrameBuf`; por eso el PPM
  del comando normal sale negro. Para ver la geometria sin ese aviso se anadio
  `PES6_GE_RASTER_SCRATCH=1`: rasteriza al framebuffer que el propio GE acaba
  de configurar (FBP/FBW/PSM, `0x9C/0x9D/0xD2`; en el arranque 0x04000000, 512,
  5551) y, si no hay ninguno, a un buffer 5551 a cero. Con
  `PES6_GE_RASTER_PPM=ruta.ppm` vuelca ese framebuffer a PPM.

### Comandos

```sh
# el de la tarea (framebuffer real del guest)
PES6_GE_RASTER_LOG=1 PES6_PRESENT=1 PES6_FRAME_OUT=frame.ppm \
  build/auto/pes6/pes6_native --run 3500000

# geometria del arranque sin esperar a sceDisplaySetFrameBuf
PES6_GE_RASTER_LOG=1 PES6_GE_RASTER_SCRATCH=1 \
  PES6_GE_RASTER_PPM=scratch.ppm build/auto/pes6/pes6_native --run 3500000

# oraculo (ISO del release material-C)
tools/oraculo_ge.sh ~/pes6data/ULES00476.iso 1234 45
```

El oraculo deja `build/ge/oracle/frame.png` (480x272) y las listas. Nuestro PPM
normal es 512x272 y negro porque el puerto aun no llega al menu; la comparacion
de pixeles no aplica todavia.

Nota de enlace: `hle_audio.cpp` usa `psprecomp::atrac`, pero
`profiles/pes6/CMakeLists.txt` no incluia `host/atrac_decoder.cpp` ni
`third_party/at3_standalone`; se anadieron para que `pes6_native` enlace.

## Dispatch de overlays por (overlay_id, pc) (2026-12-06)

El runtime de `third_party/PSPRecomp` ya puede resolver codigo de modulos que
comparten ventana de carga. API en `runtime.hpp`:

- `register_overlay(id, base, size)`: declara la ventana del modulo.
- `begin_overlay_registration(id)` / `end_overlay_registration()`: mientras
  duran, `register_function` enruta las entradas que caen en la ventana a la
  tabla del overlay, **no** al mapa global del EBOOT.
- `activate_overlay(id)` / `deactivate_overlay(id)`: activan/desactivan la
  ventana. Activar un modulo sobre una ventana ya ocupada desactiva el anterior
  (es lo que hace el cargador del juego al recargar).
- `lookup_overlay(id, pc)`, `resolve_function(pc)`, `overlay_id_at(pc)` y
  `overlay_common_pc`/`overlay_unique_pc` para diagnostico y pruebas.
- Dentro de una ventana activa la resolucion es exclusiva: si el modulo activo
  no tiene entrada para ese PC devuelve *miss*, nunca el AOT del modulo
  anterior. Fuera de overlays se usa el mapa global de siempre, asi que el
  EBOOT no cambia.

Integracion en `profiles/pes6/host/hle_core.cpp`: los ids son estables por
nombre de modulo. El HLE de `over.afs` sigue pre-registrando el corpus al leer
la cabecera, pero el overlay solo se activa al montar. Se enganchan los tres
puntos del gestor del juego con `PES6_NO_OVL_MOUNT_HOOK` como escape hatch:
`0x08879D74` (buffer MWo3), `0x0887A17C` (base copiada) y `0x0887A040`
(descriptor). `PES6_OVL_LOG=1` muestra `AOT`, `monta`, `desmonta` y
`PSPRECOMP_OVERLAY_LOG=1`/`PSPRECOMP_OVERLAY_TRACE_DISPATCH=1` la activacion y
la primera resolucion `[ovl-dispatch] overlay=N pc=...`.

El enganche de cadenas necesita `PSPRECOMP_AOT_PRODUCTION_FASTPATHS=OFF` (es
el valor de todas las configuraciones actuales): con esa opcion activada
`invoke_chained_direct` no consulta el observador y los montajes encadenados no
se verian. `PES6_NO_OVL_MOUNT_HOOK=1` desactiva el observador y vuelve al
registro global por PC (escape hatch de rendimiento, con el riesgo de AOT
obsoleto al recargar una ventana).

Pruebas con el corpus y `over.afs` reales:

```sh
# dispatch por id + recarga de la misma ventana (select -> defaultdataset)
PES6_OVL_SELFTEST=1 PES6_OVL_LOG=1 PSPRECOMP_OVERLAY_LOG=1 \
  PSPRECOMP_OVERLAY_TRACE_DISPATCH=1 build/auto/pes6/pes6_native assets/pes6_EBOOT.ELF
# -> "OK: el dispatcher usa el AOT del overlay activo, no el anterior"
# -> "OK: no se ejecuta el AOT del modulo anterior en la ventana recargada"
# -> "EBOOT 0x08804000 antes=1 despues=1 (sin cambios)"
```

La prueba de recarga usa 129 PCs comunes a `select` y `defaultdataset` (ambos
en `0x08D4E800`) y un PC exclusivo del primero: tras activar el segundo,
`resolve_function` devuelve la funcion del activo y `nullptr` para el exclusivo
del anterior.

El arranque actual **no llega a montar overlays**: con `--run 4000000` y
`PES6_OVL_LOG=1` solo se ve `[ovl] indice 36 modulos`; no hay lectura de modulo
ni `[ovl] monta`. Para no dejar la integracion sin probar se anadio
`PES6_OVL_LOADER_PROBE=<modulo>`: espera a que el gestor del juego inicialice
sus tablas, prepara el MWo3 real en un buffer del guest y ejecuta el cargador
del propio juego (`0x08879D74`) con el bucle completo. Resultado con `bootset`:

```text
[ovl] AOT overlay=1 bootset load=0x08D17800 text=0x3A84 data=0x53C funcs=1089
[ovl] copia guest OK overlay=1 bootset base=0x08D17800 (texto en load+0x80)
[ovl] activa overlay=1 base=0x08D17800 size=0x4000 funcs=1089
[ovl-probe] ... v0=0x00000001 ... state=2
[ovl-probe] cabecera_en_load=1 texto_en_load=0 texto_en_load+0x80=1
```

Es decir: la copia la hace el guest (no se duplica en el host). Con el buffer
MWo3 tal cual, el loader deja la cabecera en `load` y el texto en `load+0x80`
(esto es lo que hace el memcpy de `0x0897964C` invocado desde `0x08879D74`).
Ojo: los `lui/addiu` del propio texto de `bootset` apuntan a datos en
`load+text+0x40` (p. ej. la tabla de `0x08D1B300`), lo que solo cuadra si la
base de texto es `load`. Esa discrepancia no se ha resuelto: si el montaje real
tambien deja la cabecera en `load`, el corpus AOT generado con el `.text` en
`load` esta 0x80 B desplazado y habria que regenerarlo con el `.text` en
`load+0x80`. El dispatcher por id es independiente de ese desplazamiento.

## Overlays: el texto empieza en load+0x40 (2026-12-06)

El extractor colocaba `.text` en `load`, pero el codigo real del modulo esta
0x40 B mas arriba. Evidencia medida sobre `bootset.ovl`:

- Cabecera MWo3: `load=0x08D17800`, `text=0x3A84`, `data=0x53C`, `end=0x08D1B800`.
- `end` cuadra exacto con `load + 0x40 + text + data = 0x08D1B800`.
- Los `lui/addiu` del texto apuntan a datos en `0x08D1B300`, es decir
  `load+0x40+text+0x3C`, no a `load+0x80+text`.
- El fichero tiene 0x80 B de cabecera (nombre en +0x20, relleno hasta +0x80) y
  el primer `addiu sp,sp,-0x20` en file+0x80; el cargador copia 0x40 B utiles y
  el texto queda en `load+0x40`.

Correccion: `tools/extraer_overlays.py` usa `text_base = load+0x40` para el ELF
sintetico, la entry, los rangos, las semillas y la base de `psp_recomp --auto`.
Sin esto, el AOT de overlay quedaba 0x40 B bajo y el dispatcher no encontraba
las funciones que el juego ejecuta. La generacion local en el telefono supera
los 10 min (analisis completo); en CI tarda ~21 s, asi que el corpus de overlays
se regenera en CI.

## Rendimiento: perfilado por etapas y banco de pruebas (2026-12-08)

El backend GE por GPU ya estaba integrado en la rama local (cherry-pick de
`cf3fb30`, commit `1b3eaba`): `ge_raster` entrega triangulos, `ge_gpu_vk`
dibuja en Vulkan con cache de pipelines y texturas, y `Presenter` presenta sin
pasar por CPU. Se activa con swapchain y `PES6_GE_GPU` (0 lo desactiva);
`PES6_GE_SCALE` fija la resolucion interna (1..4).

Para saber por que no se llega a 60 FPS se anade perfilado por etapas:

- `src/ge/ge_perf.*`: cronometros RAII y contadores con `PES6_PERF=1`. Slots:
  `RasterCpu` (setup de triangulos), `GpuSubmit` (espera del submit),
  `Present`, `PresentCpu` (conversion VRAM->RGBA), `TexUpload`, y contadores
  de draws/triangulos/flushes.
- `[perf] fps=.. frame=..ms raster=.. submit=.. present=.. cpuconv=.. tex=..`
  una vez por segundo por stderr (logcat en Android).
- `tools/bench_ge.sh [SEGUNDOS] [BINARIO] [--cpu]`: ejecuta el port headless con
  presentacion Vulkan y resume fps medio/minimo y ms por etapa.
- `tools/emu_prueba.sh`: extrae las lineas `[perf]` del logcat a `perf.txt` y
  `fps.txt`, y falla el job si `FPS_MIN` esta definido y la media no lo alcanza.
- `play.cpp` activa `PES6_PERF=1` para que el APK emita las metricas en logcat.

## Hilos y pilas en el vídeo (medido con el mapa de RAM)

El oráculo crea 16 hilos en total y llega a tener **11 vivos** en el vídeo:
`user_main`, 3 `kt thread`, `thread 1`, `thread 2`, `At3 Sound Thread`,
`psmf sound`, `psmf display` y `psmf fileRead`. Los psmf piden pilas de **2 KB**
(`a3` de `sceKernelCreateThread`), los `kt` 8 KB, `thread 1/2` 64 KB y `At3`
128 KB.

El port tenía dos problemas que el mapa en vivo destapó:

- **Tope de 8 hilos vivos** en el scheduler (`while (alive < 8)`): los psmf del
  vídeo son del 9 al 11, así que no arrancaban y el anillo MPEG se quedaba sin
  paquetes (2 AUs y parado). Ahora el límite es la zona de pilas.
- **8 ranuras fijas de 128 KB** desde `0x09FF0000`: la última bajaba a
  `0x09EF0000`, 64 KB por debajo del suelo `0x09F00000`, dentro del final del
  heap. Ahora se asigna el tamaño pedido en `0x09F00000-0x09FF0000` y se libera
  al morir el hilo.

`sceKernelCreateThread` lee `a3` (tamaño de pila) como clave de orden del
scheduler, no la prioridad real (`a2`). Se mantiene así a propósito: con la
prioridad real, `At3` (0x10, la más alta) se lleva el primer turno de cada
vuelta y su decodificación AOT a -O0 (~50 s por slice) dejaría el juego sin
avanzar. La prioridad real solo se registra para el log.

## AOT: -O2 en Android y coste del acceso a memoria (2026-12-08)

- `PES6_AOT_OPT` sigue a `-O0` en el movil, pero **en Android/CI el corpus se
  compila a `-O2`** (`PES6_AOT_OPT_DEFAULT`): el AOT corre en el Snapdragon y el
  coste de compilacion cae en los runners, no en el dispositivo.
- `tools/mem_bench.cpp` mide el camino rapido del AOT (`AotFastView`) frente a un
  puntero crudo con el mismo patron: **11,4 vs 8,8 ns/acceso** (+2,6 ns, x1,30)
  sobre un barrido de 16 MB que falla cache. Es el margen que queda para el
  fastmem (mapear la RAM en su direccion y quitar la comprobacion de limite).
- El fastmem exige refactorizar `GuestMemory` en el submodulo (vectores ->
  reserva fija con guardas); se hara despues de medir el efecto de `-O2`.

## GE: present estable (sin parpadeo) y video por CPU (2026-12-08)

El parpadeo venia de alternar dos caminos de presentacion: si el target del
framebuffer mostrado no estaba en el mapa GPU (o no se habia dibujado en los
ultimos 4 frames), `Presenter` caia a la conversion CPU de una VRAM que la GPU
no escribe; el resultado alternaba frame bueno / frame viejo.

Reglas nuevas:

- Target GPU **dibujado hace poco** (`<= 4` frames): se presenta directo.
- Target GPU **existe pero esta obsoleto**: se presenta el target dibujado mas
  reciente (no se cae a CPU). Evita el parpadeo.
- **No hay target** para esa direccion: se usa la conversion CPU. Es el caso de
  los buffers de video (`0x040CC000`/`0x04154000`, formato 3), que escribe el
  decodificador y no el GE.
- `PES6_PRESENT_TRACE=1` registra la decision por frame.

## Aspecto de la imagen: 16:9 (2026-12-08)

La pantalla de la PSP es **480x272 (30:17, ~16:9)** dentro de un buffer de
512 px de stride: se recorta a 480 y se presenta con la relacion de aspecto
original (`src/ge/ge_aspect.hpp`, `fit_aspect()`; antes vivia en
`ge_vulkan.cpp`). Modos con `PES6_PRESENT_MODE`:

| Modo | Efecto | Uso |
| --- | --- | --- |
| `fit` (por defecto) | imagen completa y centrada; bandas negras en pantallas mas alargadas (p. ej. 20:9) | fidelidad en pruebas |
| `fill` | llena la pantalla sin bandas, recortando arriba/abajo | jugar a pantalla completa |
| `stretch` | ocupa todo deformando la imagen | solo referencia |

`fit` es el modo correcto para comparar con el emulador/oraculo: no cambia la
geometria. El blit previo (estirado a todo el swapchain) deformaba la imagen y
era el origen del "ladeado/estirado".

## MPEG: por que no se ve el video (2026-12-08)

### Cadena real del video (medida en el oraculo y en el EBOOT)

1. `sceMpegAvcDecode(mpeg, au, 512, 0x089EA3B4, init)` decodifica **un
   fotograma RGBA8888 de 512x272** en una variable del guest. La direccion de
   salida no es el framebuffer: es un buffer en RAM que alterna entre
   `0x0916EAB0` y `0x091F6AC0` (cuenta atras en `0x089B013C`, tabla en
   `0x089B0124`). Lo confirma el log del oraculo:
   `video: bufferAddr = 089ea3b4, *buffer = 0916eab0`.
2. El hilo **`psmf display`** del juego (`0x08821440`) hace, por fotograma:
   `sceDmacMemcpy(fb[cur], decodebuf, 0x88000)` (`0x08821510`) y justo despues
   `sceDisplaySetFrameBuf(fb[cur], 512, 3, 1)` (`0x0882153C`). `0x88000` =
   512x272x4. La tabla de framebuffers esta en `0x089B0148`:
   `{0x040CC000, 0x04154000}`.
3. Log del oraculo (video de ~18 fotogramas, 49:43.55-49:43.81):
   `sceDmacMemcpy(040cc000, 0916eab0, 00088000)` /
   `sceDisplaySetFrameBuf(040cc000, 512, 3, 1)`, alternando con `0x04154000`.
4. Al terminar, DMA de restauracion `sceDmacMemcpy(040cc000, 0927eb00,
   00134000)` y vuelta a los framebuffers de menu (`0x04000000`/`0x04044000`,
   5551).

Conclusion: **el GE no pinta el video**. El decodificador escribe en RAM y el
propio juego copia a VRAM con `sceDmacMemcpy`. El port ya implementa esa copia
(`profiles/pes6/host/hle_core.cpp`, NID `0x617F3FE6`), con traza
`[video] DmacMemcpy` para los destinos `0x04......` de mas de 256 KB.

### Donde se pierde la imagen

- **(a) Decodificador**: si `AvcStreamDecoder` no arranca (AMediaCodec no
  disponible/falla), `deliver_frame()` entrega negro. Entonces hay audio real
  (`sceMpegAtracDecode`) y video negro: `PES6_MPEG_TRACE=1` lo muestra como
  `src=black` en cada `AvcDecode`.
- **(b) Copia a VRAM**: no se pierde. La hace el hilo del juego con
  `sceDmacMemcpy`; el HLE copia de verdad (`std::memmove` sobre
  `GuestMemory::raw_pointer`, que resuelve tambien la ventana `0x04......`).
- **(c) Presentacion**: era el fallo. El hilo del juego deja
  `sceDisplaySetFrameBuf(0x040CC000, 512, 3, 1)` y los pixeles en VRAM, pero
  `GpuRenderer::has_target()` no tiene target para `0xCC000` (el GE nunca
  dibujo ahi). **Corregido el 2026-12-08** (`src/ge/ge_present.cpp`):
  - los frames con `format == 3` (8888, buffers de video `0x040CC000`/
    `0x04154000`) van **directo a la conversion CPU**, sin pasar por el
    backend GPU; un target GPU viejo ya no puede tapar el video;
  - en la rama GPU, si no hay imagen y `!gpu_->has_target(address_)`, se
    continua a la conversion CPU en vez de `return true`.

### Traza nueva: `PES6_MPEG_TRACE=1`

En `profiles/pes6/host/hle_extra.cpp`. Por cada `sceMpegAvcDecode` imprime:

```
[mpeg-trace] AvcDecode #0 frame=0 ret=0x00000000 src=decoded dec=512x272 \
  buf=0x0916EAB0 stride=512 span=0x88000 decoder=1/0 t=...ms \
  px=139264/139264 first=(0,0)=0xFF... hash=... \
  fb=0x040CC000 stride=512 fmt=3 vram=139264/139264 first=(0,0)=... hash=...
```

- `src`: `decoded` (fotograma nuevo), `repeat` (decoder retrasado, repite el
  ultimo) o `black` (no hay decoder → solo audio).
- `decoder=activo/fin`: estado de `AvcStreamDecoder`. `src=black` con
  `decoder=1/0` significa decoder vivo pero **sin producir ni un fotograma**
  (no es un fallo de presentacion).
- `px`: pixeles no negros del buffer de salida del guest y primer pixel no
  negro. Si es `0/N` el decodificador no escribio imagen.
- `fb`/`vram`: framebuffer que el host va a presentar (via
  `pes6_ge_get_framebuffer`, referencia debil para builds sin Vulkan) y
  pixeles no negros que hay en esa VRAM. `vram>0` con `fb=0x040CC000` prueba
  que la copia del juego funciono y que el fallo es solo de presentacion.
- Tambien traza `RegistStream` (uid 0 = AVC, 1 = ATRAC), el fin de stream de
  `GetAvcAu` y `AvcDecodeStop`.

Combinar con `PES6_PRESENT_STATS=1` (direccion/stride/formato presentados) y
`PES6_PRESENT_TRACE=1` (decision GPU/CPU y aviso "gpu sin target").

### Siguientes pasos

1. Presentacion: en la rama GPU de `Presenter::present()`, si
   `!gpu_->has_target(address_)`, continuar a la conversion CPU en vez de
   `return true` (es el caso unico del video).
2. En dispositivo, arrancar con `PES6_MPEG_TRACE=1` y comprobar que los 18
   primeros `AvcDecode` salen `src=decoded` y con `px` no nulo. Si sale
   `src=black`:
   - `decoder=0/0` → AMediaCodec no arranco (log `[mpeg] no se pudo
     configurar/iniciar MediaCodec`).
   - `decoder=1/0` → el decoder vive pero no entrega imagenes. Sospechoso
     directo: `avc_decoder.cpp:216` (`const bool render = info.size > 0;`).
     Con salida a superficie (`AMediaCodec_configure(..., window, ...)`),
     `BufferInfo.size` suele ser 0 aunque el frame se haya decodificado, asi
     que se libera con `render=false` y `drain_images()` no se llama nunca.
     Hay que liberar con `render=true` salvo
     `AMEDIACODEC_BUFFER_FLAG_CODEC_CONFIG`/EOS. **No corregido en esta
     sesion** (fuera del alcance de rutas asignado).
3. Si `src=decoded` y `vram=0` mientras `fb=0x040CC000`, revisar que el hilo
   `psmf display` corre y que su `sceDmacMemcpy` aparece en el log
   (`[video] DmacMemcpy #... dst=0x040CC000 len=0x88000`).
4. `0x040CC000` se usa tambien como lista GE scratch durante el resto del
   juego (9.400 enqueues). Durante los 18 fotogramas de video no se enqueue
   ninguna lista ahi, asi que el solape es seguro; no reutilizar esa direccion
   como target GPU.


## GE: TWRAP y orden de canales (2026-12-08)

- `0xC7` TWRAP se lee ahora completo: bits 0-1 modo U y bits 8-9 modo V
  (0 repetir, 1 clamp, 2 espejo; 3 reservado se trata como clamp). Antes solo
  se miraba el bit 0 de cada eje, asi que el espejo se degradaba a repetir.
  Helpers puros en `src/ge/ge_gpu.hpp` (`twrap_u`, `twrap_v`, `wrap_coord`) que
  comparten la ruta CPU (`ge_raster.cpp`) y la GPU (`ge_gpu_vk.cpp`).
- `GpuDrawState` gana `wrap_u`/`wrap_v` y conserva `clamp_u`/`clamp_v`: si
  `wrap_*` queda a 0 se usa el clamp de siempre, de modo que el estado sin
  TWRAP no cambia. El backend Vulkan crea 8 samplers base (repetir/clamp x
  filtro, indices 0-7 intactos) y 10 mas con espejo en algun eje
  (`VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT`). La clave del descriptor pasa a
  5 bits de sampler.
- `ge_formats.cpp`: `convert_texture()` usaba `decode16()` (R en los bits
  altos, orden equivocado) para los texeles de 16 bits y para la CLUT; ahora
  usa `decode_ge16()` (orden PSP: R en los bits bajos). `decode16()` se
  elimina para no dejar una API que devuelva colores con los canales
  cambiados.
- `ge_formats_test`: patrones 565/5551/4444 con bits conocidos (R en el canal
  R, azul en B), `convert_texture` rojo/azul y CLUT4 en orden GE, y pruebas de
  `twrap_u`/`twrap_v`/`wrap_coord` (repetir, clamp y espejo). `ctest` 7/7 en
  `build/gecheck`.

## GE: texto fantasma / desdibujado al cerrar ventanas (2026-12-08)

El shader del GE descartaba todo pixel con alfa 0 (`if (c.a <= 0.0) discard`).
El raster CPU de referencia (que coincide con PPSSPP) **escribe** esos pixeles
y deja que el blend decida; el GE real tambien. Al descartarlos, los quads de
limpieza/fade con alfa 0 no sobrescribian el fondo y quedaba el frame anterior:
texto fantasma y aspecto de desdibujado en las transiciones.

- `src/ge/shaders/ge.frag`: se elimina el descarte por alfa 0; solo queda el
  alpha test cuando el juego lo habilita.
- Efecto lateral esperado: los sprites con texeles transparentes y blend
  deshabilitado se dibujan como el hardware (caja), igual que la ruta CPU.

## GE: escala interna 1x por defecto (2026-12-08)

`PES6_GE_SCALE` estaba a 2 por defecto (1024x544 internos, 4x pixeles). En el
movil eso pesa demasiado para 60 FPS, asi que el defecto pasa a **1**
(512x272); `PES6_GE_SCALE=2..4` sigue disponible para calidad.

### Corrección aplicada (2026-12-08)

`avc_decoder.cpp` liberaba el buffer con `render = (info.size > 0)`. El codec
está configurado **con superficie** (`AImageReader` YUV_420_888), y en modo
superficie `BufferInfo.size` suele ser 0 aunque el frame se haya producido: el
vídeo nunca se renderizaba (solo audio). Ahora se renderiza todo salvo
`CODEC_CONFIG`, y `drain_images()` recoge cada frame. Junto con el present por
CPU para direcciones sin target GE, el vídeo debe verse.

## Validación en emulador (2026-12-08)

Run `emulador` en PES6-Recomp-CI con la rama `app-android` (48126505004,
12,5 min): APK x86_64 compila e instala. El log confirma arranque (`entry
0x089943DC`, 105.945 funciones, 229 imports, AAudio). **No hay frames**: tras
`start thread user_main` aparece `[miss] pc=0 (fin de hilo)` y el juego no avanza
(es el estancamiento de arranque de hilos KT/UMD, no GE). Tampoco hay líneas
`[perf]` porque solo se emiten al presentar.

Banco de pruebas: `tools/emu_prueba.sh` desactiva ahora la confirmación de
pantalla completa e intenta cerrar diálogos del sistema para que las capturas
muestren el juego.

## Replay offline de un frame real (2026-12-08)

Sin depender del arranque del port, se reproduce el menu del oraculo con nuestro
raster:

- `tools/captura_replay.py`: PPSSPPHeadless con `--log`, **pausa la CPU**, vuelca
  RAM completa (0x08800000-0x0A000000), VRAM (2 MB), el historial de
  `sceGeListEnQueue` y una captura del mismo instante.
- `tools/ge_replay_frame`: aplica las listas en orden con estado persistente y
  escribe el framebuffer a PPM.
- Lecciones: las texturas del menu viven en **RAM alta** (`0x099EC4C0` CLUT8 del
  atlas de iconos y `0x09C12DC0` CLUT4 de la fuente, esta ultima por encima de
  0x09C00000); con 2 MB o 20 MB de RAM el texto salia como barras. El swizzle y
  la paleta decodificados coinciden **100%** con `gpu.buffer.texture` de PPSSPP.
- Resultado: menu identico (texto incluido); diff medio 3,8/255 con maximo
  localizado de 98 (cuantizacion/blend entre raster CPU y PPSSPP).
- `PES6_GE_UV_TRACE=1` imprime tipo de UV, through, textura y escala/offset.

## Codec AVC: revision y validacion (2026-12-08)

### Que hay en `assets/pes6.pmf`

`ffprobe` sobre el PMF real: **H.264 480x272, 29,97 fps, 89,86 s, 2698 AU,
`yuvj420p` (rango completo)**, 1,15 Mbit/s. El PSMF declara 480x272
(30x16, 17x16) y el juego pide `frameWidth=512` a `sceMpegAvcDecode`, asi que
el buffer del guest es 480 px de imagen + 32 px de padding por fila.

### Salida del decoder: ByteBuffer (nuevo camino por defecto)

`AvcStreamDecoder` usaba `AImageReader` sobre un `ANativeWindow`, que depende
de gralloc y no funciona fuera de una app (en Termux: "gralloc-mapper is
missing"). Ahora decodifica a **ByteBuffer** (`configure(fmt, nullptr, ...)`),
sin ventana ni ImageReader; `PES6_AVC_SURFACE=1` recupera la ruta antigua.
La salida del codec en el dispositivo es `color-format=21` (semiplanar NV12),
`stride=480`, `slice-height=272`, crop completo; se soportan ademas el layout
planar (19) y el crop/stride que declare el codec.

### Validacion contra una referencia independiente

`tools/pmf_decode_test <pmf> [frames] [--out DIR]` decodifica con el mismo
decoder del HLE y deja PPM. Comparados 60 fotogramas con `ffmpeg -i
assets/pes6.pmf` (misma fuente, `-pix_fmt rgb24`):

| frame | media | max | >8 |
| --- | --- | --- | --- |
| 0 | 0,00 | 0 | 0,0 % |
| 1 | 0,00 | 0 | 0,0 % |
| 2 | 0,00 | 1 | 0,0 % |
| 10 | 0,01 | 1 | 0,0 % |
| 30 | 0,01 | 1 | 0,0 % |
| 59 | 0,02 | 1 | 0,0 % |

Es decir: el troceado en AU (Annex-B, SPS/PPS, first_mb_in_slice), el orden de
presentacion y la conversion YUV->RGB son correctos (diferencia de redondeo de
1 nivel). La prueba esta en `ctest` (`pmf_decode_test`, 77 = SKIP si la
plataforma no tiene MediaCodec).

### Correcciones

- **Alfa**: el buffer de `sceMpegAvcDecode` sale con **A=0** en hardware
  (PPSSPP enmascara `0x00FFFFFF` en `writeVideoLineRGBA`). Ahora tambien
  (antes 255), incluido el fotograma negro de reserva.
- **Rango de color**: el stream es de rango completo (hay Y=0 e Y=255), asi que
  se usa BT.601 full-range. PPSSPP fuerza `srcRange=0` (limitado) en
  `sws_setColorspaceDetails`, lo que recorta negros/blancos; no se imita.
- **Presentacion 480 vs 512**: la PSP muestra 480x272 aunque el buffer tenga
  stride 512. El presenter CPU se inicializaba en 512x272 y leia las 512
  columnas (imagen comprimida un 6,7 % y 32 px de padding a la derecha). Ahora
  se inicializa en 480x272 y lee con `stride_` (la ruta GPU ya recortaba a
  480xscale). `ge_present_test` usa 480x272 con stride 512.

## Video negro: hilos psmf sin turno (2026-12-09)

Emulador (run 48280873618, `PES6_MPEG_TRACE=1`): los tres hilos `psmf sound`
(prio 61), `psmf display` (62) y `psmf fileRead` (64) se crean y arrancan pero
`[seq]` muestra `corridas=0` durante los 190 s, mientras `user_main` (prio 32)
acumula ~80.000 slices en `0x08821628`/`0x088224D4`: sondea
`sceMpegRingbufferAvailableSize` (`0x08821460..`, funcion `0x088215F8`: «flag 4
o anillo lleno») sin ceder. Sin `psmf display` no hay `sceDmacMemcpy` ni
`SetFrameBuf` de formato 3: pantalla negra.

Causa: desde el scheduler por prioridad real (5b09858) el hilo de menor numero
siempre gana; antes el orden por tamano de pila (psmf = 2 KB) los adelantaba por
casualidad. Arreglo: anti-inanicion en `run_slice` (`play.cpp`): tras 200 slices
seguidos del mismo hilo, un slice al listo que lleva mas sin correr (log
`[sched] anti-inanicion`). Otros arreglos del mismo analisis: alfa opaco al
presentar frames de video (el decoder deja A=0 como el hardware),
`sceAudioOutputBlocking` sin espera activa y `env.txt` para activar trazas en el
APK. Referencia consultada: PES6ANDROIDPORT (`docs/11-audio.md`, intro negra por
`sceDisplayGetFramePerSec` entero; ya corregido aqui el 2026-12-09).

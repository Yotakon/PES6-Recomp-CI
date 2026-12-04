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

`psp_analyze` (framework f6e7d415) sobre el mismo ELF:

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

`psp_analyze` propone 5.738 funciones, pero **1.267 están fuera de `.text`**
(hasta `0x089D6068`): son punteros de datos materializados que el analizador
marca como código. De las 4.471 que caen dentro de `.text`, solo una usa
instrucciones no soportadas (VFPU pendiente).

`tools/filtrar_funciones.py` deja **4.470 funciones** listas para AOT. Sin ese
filtro, un "función" de datos en `0x089A5A44` genera un `switch` de 375 bloques
que rompe el lowers (usa `local_pc` en la variante sin `local_pc` declarado).
Con el filtro, el corpus son 15 lotes de 300 (34 MB de C++), 6,8 s de generación.

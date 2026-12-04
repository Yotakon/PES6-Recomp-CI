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

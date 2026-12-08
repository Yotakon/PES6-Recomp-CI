# Mapa del juego (PES 6 PSP, ULES00476) - observado en PPSSPP y en el host

Fuente: `tools/oraculo_trazas.sh` (PPSSPPHeadless b912959/f7aa547 de las ramas
`PPSSPP-test*` de Yotakon/PES-PSP) y los logs del host Android. Cada hallazgo
nuevo de un log se anade aqui.

## Arranque observado en PPSSPP (20 s emulados, sin partida guardada)

A los 15 s la pantalla es el selector de idioma (English/Francais/Deutsch/
Italiano/Espanol): es la primera meta visible del port.

Orden de las primeras llamadas: `SetCompiledSdkVersion`, `CreateThread`/
`StartThread` (`user_main` 0x089944B0), `AllocPartitionMemory`, `StdoutPuts`,
`CreateCallback` x4, `RegisterExitCallback`, `CreateSema` x9, `CreateEventFlag`,
`RegisterSubIntrHandler`/`EnableSubIntr` x3, `GeSetCallback` (callback
0x08987460), `GeListEnQueue`, `DisplaySetMode`, `UmdRegisterUMDCallBack`,
`UmdActivate`, `UmdWaitDriveStatCB`, `CtrlSetSamplingMode/Cycle`, `IoDevctl`,
`IoOpen("umd0:")`, 3 hilos `kt thread`, `IoOpenAsync` de `0_sound.afs`,
`0_text.afs`, `e_text.afs`, `over.afs`, `IoGetstat(over.afs)`, 7 x
`sceKernelLoadModule` + `StartModule` (modulos .prx de USRDIR: PPSSPP los
simula), `UtilityLoadUsbModule/NetModule/AvModule`, `AudioChReserve` x4, SAS
y `sceAudioOutputPannedBlocking`.

## Hilos (entrada)

| Hilo | Entrada | Prioridad |
| --- | --- | --- |
| `user_main` | 0x089944B0 | 0x20 |
| `kt thread` x3 | 0x0882CE90 / 0x0882CE60 / 0x0882CE14 | 0x15-0x17 |
| `thread 1` | 0x088CA0CC | 0x12 |
| `thread 2` | 0x088CA084 | 0x11 |
| `At3 Sound Thread` | 0x088CADBC | 0x10 |

Los `kt thread` esperan en el semaforo del `jal 0x08998BBC` (0x0880CDE4) y el
hilo principal los despierta con `sceKernelSignalSema`; cada tarea abre el
contenido **por sector**: `disc0:/sce_lbn0x7f310_size0x4000` y lee con
`IoReadAsync`. Los sectores salen de `sceIoGetstat(fichero)`, campo
`st_private[0]` (+0x40 de `SceIoStat`). El host ya lo implementa
(`kLbnArchivos` en `hle_core.cpp`).

## Direcciones de interes

| Direccion | Que es |
| --- | --- |
| 0x088194A4 | `jal` a `sceDisplayGetVcount` (import 0x08998D54); el bucle de frame lo sondea |
| 0x0888D298 | maquina de escenas (estado en 0x08A0C9A0, tabla en 0x089A168C) |
| 0x089F5E08/10/18 | cabezas de las tres listas de tareas que esperan los estados 2/4 |
| 0x08879A18/D74, 0x0887A17C/040 | gestor de modulos (overlays): init, instalar, montar, callback |
| 0x08987460 | callback de interrupcion del GE (`sceGeSetCallback`) |
| 0x08AA2E5C | contexto grafico del GE (ver `tools/wsdbg_ppsspp.py ge-ctx`) |

## Ficheros de la UMD (sector inicial, tamano)

`0_sound.afs` 0x55E60/0x14A50000, `0_text.afs` 0x5A60/0x28200000, `e_text.afs`
0x80570, `over.afs` 0x7F300/0x938000, `pes6.pmf` 0x93450/0xC55000, `s_text.afs`
0x901E0 (f/g/i/j_text 0x837E0/0x86A50/0x89CC0/0x8CF30).

## Mapa de memoria

El reparto completo de RAM, EDRAM, ventanas de overlays y heap está en
`docs/MEMORIA.md`; se regenera con `tools/mapa_ram.py`.

## Herramientas

- `tools/oraculo_trazas.sh PPSSPPHeadless ISO [seg]`: traza de referencia.
- `tools/comparar_trazas.py ref.log PES6Recomp_log.txt`: funciones que PPSSPP
  llama y el host no.
- `tools/leer_log.py log`: pone nombre a los NID de `[hle-ini]`/`[hle-traza]`/
  `[hle-cuentas]`.
- En el log de la app: `[hle-ini]` (600 primeras llamadas), y cuando el estado
  de escena no cambia en 10 s, `[hle-traza]` (ultimas 120), `[hle-cuentas]`
  (llamadas por NID) y `espera` (hilos bloqueados).

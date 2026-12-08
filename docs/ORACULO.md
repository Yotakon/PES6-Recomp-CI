# Oraculo PPSSPPHeadless

Referencia de comportamiento del juego para el port: lo que PES 6 **carga, pide y
hace** en cada fase (boot, idioma, Option File, logos, video, titulo, menu y
partido). Se usa para implementar el HLE/GE/entrada que falta y para comparar con
`pes6.log` (`tools/comparar_trazas.py`).

## Binario y condiciones

- Unico permitido: `~/pptest/PPSSPPHeadless-native/PPSSPPHeadless`.
- Siempre `taskset -c 0-3 nice -n 19`, en segundo plano con log.
- Graficos software, CPU interpreter (`--graphics=software --cpu=interpreter`).

## Mando scriptado (`--press`)

`--press "SEGUNDO:MASCARA[:DURACION],..."`, en **segundos emulados**; la mascara
es numerica (sceCtrl).

| boton | mascara | boton | mascara |
| --- | --- | --- | --- |
| SELECT | 1 | TRIANGULO | 4096 |
| START | 8 | CIRCULO | 8192 |
| ARRIBA | 16 | CRUZ | 16384 |
| DERECHA | 32 | CUADRADO | 32768 |
| ABAJO | 64 | L | 256 |
| IZQUIERDA | 128 | R | 512 |

## Orden real verificado en PES 6 PAL (`ULES00476`)

1. **Idioma** (~30 s): menu de idioma; CRUZ confirma.
2. **Option File** (antes de los logos): "No Option File found"; CIRCULO abre,
   START confirma y CRUZ guarda -> "Save completed" (1.190 KB).
3. **Logos Konami / JFA**.
4. **Video de intro**: se puede saltar con START o CRUZ.
5. **Pantalla de titulo**: START.
6. **Menu principal** (MATCH preseleccionado).
7. **Partido**: MATCH -> Exhibition -> Player Settings (CRUZ) -> equipos ->
   alineacion -> kickoff. En la prueba se llego al partido a ~145-155 s
   emulados (1st, 01:26, 0-0).

## Secuencias probadas

Sin memstick (crear Option File), hasta el menu:

```
--press "30:16384,40:8,45:16384,50:8,55:16384,58:8192:0.3,62:8:0.3,66:16384:0.3,70:16384:0.3,75:8:0.3"
```

Con memstick ya guardado, hasta el partido (usada en la referencia):

```
--press "35:8,40:16384,45:8,50:16384,55:8,60:16384,65:16384,70:16384,75:16384,
80:16384,85:16384,90:8,95:16384,100:16384,105:16384,110:16384,115:16384,
120:8,125:16384,130:16384,135:8"
```

Notas:

- El Option File se escribe en el memstick; usar uno **escribible**
  (`--memstick DIR`, copia de `~/pptest/ms`).
- Para el log completo: `LOG=1` (con `-v --log`); ocupa decenas de MB.
- `--save-state FILE` guarda el estado al final; util para repetir el partido sin
  rehacer el boot.
- Capturas con `--screenshot-at="SEG:PNG,..."`.

## Herramientas

- `tools/oraculo_partido.sh ISO DIR [PRESIONES] [SEGUNDOS] [TIEMPOS]`.
- `tools/oraculo_menu.sh` (frames del menu), `tools/oraculo_trazas.sh` (HLE).
- `tools/comparar_trazas.py` (oraculo vs `pes6.log`).

## Evidencia

- `build/evidencia/oraculo_partido/` (45 s, boot/video).
- `build/evidencia/partido_cal*/` (calibracion hasta el partido).
- `build/evidencia/partido_ref/` (referencia completa, `ref.log`, capturas y
  `match.state`).

## Referencia medida en partido (2026-12-08)

Ejecucion completa hasta partido (`-v --log`, 170 s emulados): 1.673.377 lineas,
208 MB, **129 funciones HLE** distintas. Resumen con
`tools/resumen_oraculo.py build/evidencia/partido_ref/ref.log`.

Llamadas mas frecuentes (lo que el juego usa de verdad en partido):

| llamada | veces |
| --- | --- |
| sceSasGetEnvelopeHeight | 433.621 |
| sceKernelWaitSema / SignalSema | 171.363 / 171.358 |
| sceGeListEnQueue | 121.109 |
| sceAudioOutputPannedBlocking | 30.287 |
| sceDisplayWaitVblankStartCB | 9.913 |
| sceCtrlReadBufferPositive | 9.519 |
| sceDisplaySetFrameBuf | 9.508 |
| sceGeDrawSync | 9.493 |
| sceDisplayGetCurrentHcount | 9.489 |
| sceDisplayWaitVblankStart | 6.907 |
| sceKernelReferEventFlagStatus | 2.654 |
| sceKernelDelayThread | 2.620 |
| sceMpegRingbufferPut | 2.574 |
| sceKernelReferSemaStatus | 1.875 |
| sceAtracDecodeData | 1.161 |
| sceKernelGetGPI | 961 |
| scePowerTick | 648 |
| sceIoReadAsync / PollAsync | 586 / 289 |

Implicaciones para el port:

- El audio del juego es **SasCore + sceAudioOutputPannedBlocking**; sin ese
  camino (y sin los hilos kt) no hay sonido.
- El bucle de partido es **GeListEnQueue + DrawSync + SetFrameBuf +
  WaitVblankStart(CB) + GetCurrentHcount** cada frame: el GE y el display deben
  ir a 60 Hz.
- `sceMpegRingbufferPut`/`AtracDecodeData` aparecen tambien fuera del video
  (streaming de datos).
- La sincronizacion es intensa (171k esperas/señales): el scheduler y los
  semaforos deben comportarse como el kernel, no como stubs.

Estado del port frente a esta referencia: nuestro `pes6.log` se queda antes:
los hilos kt esperan `WaitSema(0)`, no hay `AvcDecode`, ni Sas/AudioOutput, ni
GeListEnqueue de partido. El primer objetivo es cerrar ese salto y comparar
las secuencias con `tools/comparar_trazas.py`.

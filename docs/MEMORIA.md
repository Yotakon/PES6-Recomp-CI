# Mapa de memoria (PES 6 PSP, ULES00476)

Mapa estático del espacio del guest, reconstruido de los propios ficheros del
juego (EBOOT y los 36 overlays de `over.afs`) y del log del oráculo. Se
regenera con:

    ./tools/mapa_ram.py --log build/evidencia/partido_ref/ref.log

y sirve para saber qué hay en cada dirección antes de tocar el HLE o el
rasterizador (framebuffers, ventanas de overlays, heap) y para detectar
solapes.

## Mapa físico

| Rango | Tamaño | Qué es |
| --- | --- | --- |
| `0x00010000-0x00014000` | 16 KB | scratchpad (el host lo aliasa en `0x0A000000`) |
| `0x04000000-0x04200000` | 2 MB | EDRAM: framebuffers y listas GE |
| `0x08000000-0x08800000` | 8 MB | RAM del kernel (el juego no la ve) |
| `0x08804000-0x09C0C000` | 20,03 MB | imagen del EBOOT: 1 segmento `PT_LOAD` rwx, `filesz` 1,9 MB + 18,2 MB de bss reservada |
| `0x09C10000-0x09F00000` | 2,94 MB | heap del host (`sceKernelAllocPartitionMemory`) |
| `0x09F00000-0x0A000000` | 1 MB | libre en el port (en el oráculo, pilas de hilos) |

El ELF tiene un único `PT_LOAD` en `0x08804000` (`filesz 0x1D2070`,
`memsz 0x1408000`, `entry 0x089943DC`). Los overlays se cargan **dentro** de esa
bss reservada, no en memoria aparte.

## EDRAM

Del oráculo (542 s, partido completo): cuatro framebuffers de 512×272.

| Dirección | Tamaño | Formato |
| --- | --- | --- |
| `0x04000000` | 272 KB | 5551 (stride 512) |
| `0x04044000` | 272 KB | 5551 (stride 512) |
| `0x040CC000` | 544 KB | 8888 (vídeo) |
| `0x04154000` | 544 KB | 8888 (vídeo) |

Total 1,86 MB de los 2 MB de EDRAM. El resto lo ocupan las listas GE (449 de
las 453 listas viven ahí, ver `docs/PERFIL_RECURSOS.md`).

## Ventanas de carga de overlays

Los 36 módulos de `over.afs` comparten 11 ventanas; cada ventana es un
intervalo que se reutiliza módulo a módulo.

| Ventana | Fin | Usado | Módulos |
| --- | --- | --- | --- |
| `0x08AA6000` | `0x08C15880` | 1,44 MB | memorycard, gameanime2_dummy |
| `0x08C16000` | `0x08CD5300` | 765 KB | leagueWork, netlib, training_* |
| `0x08CD5800` | `0x08D17300` | 263 KB | select1, formation |
| `0x08D17800` | `0x08D4E700` | 220 KB | enter, title, bootset, result, ending, mc_conv, training_free |
| `0x08D4E800` | `0x090CB280` | 3,49 MB | game, select, lobby, league_common, defaultdataset |
| `0x08E9B800` | `0x08F19C00` | 505 KB | leaguecup, masterleague, connect |
| `0x08F1A000` | `0x09064680` | 1,29 MB | edit, https |
| `0x090CB800` | `0x090FD100` | 198 KB | training_common, realcondition* |
| `0x090FD800` | `0x090FF200` | 6,5 KB | ime |
| `0x09116800` | `0x09C0B080` | 10,96 MB | dlheaparea (solo bss) |
| `0x09C0B800` | `0x09C0BA00` | 512 B | filelist |

Los huecos entre ventanas son de 1-2 KB: el linker del juego las empaquetó
estáticamente, así que este mapa es el real, no una aproximación.

## Heap

- **Oráculo**: una única `sceKernelAllocPartitionMemory(2, "UserSbrk", 3,
  0x24B000, 0x1000)` en todo el partido. Es el *sbrk* del juego: 2.404.352 B.
  Con `type=3` (variante alineada, no es `Low`/`High`/`Addr` del SDK) PPSSPP la
  coloca arriba, cerca de `0x09DA8000`.
- **Port**: el host ignora esa preferencia y la sirve en `0x09C10000`; el juego
  usa la dirección devuelta como base, así que funciona igual. Quedan 675.840 B
  de margen en el heap del host (`0x09C10000-0x09F00000`), suficiente porque el
  juego no vuelve a pedir bloques.

## Hallazgos

1. **`dlheaparea` reserva casi todo el hueco bajo el heap**: 10,96 MB de bss de
   `0x09116800` a `0x09C0B080`: deja solo 3,9 KB hasta el fin de la imagen
   (`0x09C0C000`) y 1,9 KB hasta la ventana de `filelist`. Confirma que el heap
   del host no puede empezar más abajo.
2. **`game` se solapa con `edit` (1,29 MB) y con `masterleague` (505 KB)**: el
   texto de `game` termina en `0x090CB280`, por encima del inicio de esas dos
   ventanas. No pueden estar cargadas a la vez; el juego las descarga antes de
   cambiar de modo. Importante para el dispatcher AOT: activar `edit` mientras
   `game` sigue "montado" deja el overlay de `game` pisado.
3. **`filelist` carga en `0x09C0B800`**, 1,5 KB antes del fin de la imagen: no
   hay sitio para nada más ahí arriba.
4. El log de PPSSPP imprime la dirección de `sceDisplaySetFrameBuf` en hex pero
   el stride y el formato en decimal (`(04044000, 512, 1, 1)`). Leerlos como hex
   da stride 1298 y framebuffers de 690 KB; ya está contemplado en la
   herramienta.

## Herramienta

`tools/mapa_ram.py`:

    ./tools/mapa_ram.py                        # ELF + over.afs
    ./tools/mapa_ram.py --log ref.log          # + heap, pilas y framebuffers reales
    ./tools/mapa_ram.py --celda 64K            # mapa ASCII más fino
    ./tools/mapa_ram.py --todo                 # detalle región a región
    ./tools/mapa_ram.py --json mapa.json       # datos para otras herramientas

Falla (código 1) si un overlay se sale de la imagen o invade el heap del host;
los solapes entre ventanas que no coexisten salen como aviso.

## Medidor en vivo (`[ram]`)

El host vuelca el mapa que él mismo decide (el resto es fijo):

- **al arrancar** y **cuando detecta un bloqueo** (estado de escena sin cambios
  10 s);
- **cada minuto** en el APK (no se pueden poner variables de entorno); con
  `PES6_RAM=N` se cambia el periodo y con `PES6_RAM=0` se apaga. En el host
  nativo: `PES6_RAM=10 ./pes6_native --run 200000000`.

Líneas que emite:

```
[ram] ---- bloqueo t=5130ms ----
[ram] heap 0x09C10000-0x09F00000 usado=2404352 libre=675840 bloques=1
[ram]   heap uid=277 'UserSbrk' tipo=3 base=0x09C10000 tam=0x24B000 fin=0x09E5B000
[ram] pilas 0x09F00000-0x09FF0000 usadas=... hueco_max=... hilos=... fallos=0
[ram]   pila uid=442 'psmf display thread' base=0x09F... tam=0x1000 sp=0x09F...
[ram] overlays montados=2 conocidos=36
[ram]   overlay id=4 game load=0x08D4E800 text=0x34A638 bss=0x18280 fin=0x09... INTACTO
[ram]   fb 0x04000000 stride=512 fmt=1 tam=278528 veces=9490
[ram] host rss=...KB
```

`INTACTO`/`CAMBIADO` sale de comparar el hash del texto en RAM con el del primer
volcado tras montar: si otro módulo lo pisó, se ve aquí.

### Comparar con el mapa normal

```
./tools/mapa_ram.py --vivo PES6Recomp_log.txt
```

Coteja el último volcado con el mapa estático y con el inventario del oráculo
(`build/evidencia/partido_ref/ref.log` por defecto: hilos, heap y
framebuffers) y saca:

- `FALLO`: bloque fuera de su zona, pila que no cabe, overlay con el texto
  cambiado o ventana distinta de la del fichero;
- `NOTA`: hilos/heap/framebuffers que el oráculo creó y en ese volcado no están.

### Reparto de pilas

Las pilas no son ranuras fijas: se reparte `0x09F00000-0x09FF0000` con el
tamaño que pide el juego en `a3` de `sceKernelCreateThread` (2 KB los psmf,
8 KB los `kt thread`, 64 KB `thread 1/2`, 128 KB `At3`), y se devuelve el hueco
en cuanto el hilo muere. Así caben los 11 hilos que el oráculo tiene vivos en
el vídeo; antes había un tope de 8 y los psmf se quedaban fuera.

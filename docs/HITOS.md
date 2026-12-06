# Hitos de aceptacion

Un hito solo esta terminado si **pasan todas** sus comprobaciones, desde un
arbol limpio y con la evidencia guardada. Una captura, un log suelto o una
parada "esperada" no sustituyen a un gate que devuelva codigo 0.

## Convenciones

- Binario de referencia: `build/auto/pes6/pes6_native` compilado en Release con
  el corpus y los assets vigentes. Las rutas de esta pagina son relativas a la
  raiz del repo.
- Evidencia local en `build/evidencia/<hito>/` (ignorada por git): frames,
  logs, hashes y salidas de los comandos. Nunca se commitea material del juego.
- Cada gate se ejecuta tres veces seguidas; las tres deben pasar. La unica
  excepcion es el oraculo, que se genera una vez y se reutiliza si su SHA-256
  no cambia.
- Se anota en el log la version del binario (`--run` sin argumentos imprime
  `entry`, funciones e imports), el SHA-256 de los assets y el commit.
- Si un fallo de traduccion se oculta con `PES6_NO_SKIP` o con el hook de
  saltos, el hito no cuenta: un despacho sin funcion no puede desaparecer del
  recuento.

## Resumen

| # | Hito | Gate principal |
| --- | --- | --- |
| 1 | Primer frame | PPM 512x272 presentado y `verificar_frame.sh` contra el menu del oraculo con salida 0 |
| 2 | Menu navegable | Entrada reproducible y navegacion ida/vuelta con frames distintos y retorno estable |
| 3 | Partido | Kickoff, reloj avanzando y 60 s de juego sin paradas no controladas |
| 4 | Audio | PCM de juego no silencioso y dispositivo AAudio abierto |
| 5 | Guardado | Opciones escritas, proceso reiniciado y opciones leidas |
| 6 | App Android | Corpus generado en el telefono y APK release firmada que actualiza sobre la anterior |

## 1. Primer frame

**Objetivo:** el juego llama a `sceDisplaySetFrameBuf` y el host presenta ese
framebuffer como un PPM 512x272 comparable al oraculo de PPSSPP, cuya zona
visible es 480x272. El oraculo es la pantalla de seleccion de idioma (primer
menu de PES 6), no el primer frame negro del arranque.

**Estado 2026-12-06 (tarde):** el arranque llama a `sceDisplaySetFrameBuf`
(0x04044000, 512 px, formato 5551) y el Presenter Vulkan genera un PPM de
417.792 bytes con `ok=1`, pero el contenido sigue siendo **negro uniforme**:
las listas GE se capturan y aun no se ejecutan contra el renderer. El gate
falla con salida 2, que es el resultado esperado hasta que exista el interprete
GE (estado + vertices). No se sube la tolerancia para disimularlo.

### Origen del oraculo de menu

```sh
mkdir -p build/evidencia/primer_frame/oraculo
tools/oraculo_menu.sh "$HOME/pes6data/ULES00476.iso" \
  build/evidencia/primer_frame/oraculo 1235 "0 3 6 9 12 15 18" \
  > build/evidencia/primer_frame/oraculo.log 2>&1

# Frames 0 y 3 s: negro. Desde 6 s: seleccion de idioma (English/Francais/
# Deutsch/Italiano/Espanol), que se mantiene hasta 18 s.
# El elegido es el de 15 s; se copia como referencia fija del gate.
cp build/evidencia/primer_frame/oraculo/oraculo_015.png \
   build/evidencia/primer_frame/oraculo/menu.png
cp build/evidencia/primer_frame/oraculo/oraculo_015.bin \
   build/evidencia/primer_frame/oraculo/menu.bin
sha256sum build/evidencia/primer_frame/oraculo/menu.png
# 1607f07faf59e9d1c599dd7d66485146d048921560cd5b33ae52c859cd1a26a6
```

`oraculo_menu.sh` lanza el unico PPSSPPHeadless permitido
(`~/pptest/PPSSPPHeadless-native/PPSSPPHeadless`, b912959) con `taskset -c 0-3`
y `nice -n 19` en segundo plano, captura a tiempos **emulados** y deja
`comando.txt`, `info.tsv`, `capturas.tsv`, `contacto.png` y `SHA256SUMS`.
`eleccion.txt` justifica el frame: 330 colores, 54.9 % de pixeles fuera del
color dominante y bbox 36,55..443,230; coincide bit a bit con el oraculo
anterior de `build/ge/oracle/frame.png`.

### Frame del port y gate

```sh
PES6_PRESENT=1 PES6_FRAME_OUT=build/evidencia/primer_frame/frame.ppm \
  build/auto/pes6/pes6_native --run 3500000 \
  > build/evidencia/primer_frame/run.out \
  2> build/evidencia/primer_frame/run.log

tools/verificar_frame.sh build/evidencia/primer_frame/frame.ppm \
  build/evidencia/primer_frame/oraculo/menu.png \
  --out-dir build/evidencia/primer_frame \
  > build/evidencia/primer_frame/verificar.log 2>&1
echo $? > build/evidencia/primer_frame/verificar.exit
```

Comprobaciones:

1. `run.log` contiene `[ge] present 512x272 swapchain=si`; no contiene
   `backend Vulkan no disponible`, `No recompiled function` ni
   `sin hilos listos`.
2. `frame.ppm` es un PPM `P6`, cabecera `512 272`, maxval 255 y exactamente
   `512 * 272 * 3 = 417792` bytes de pixeles. Lo valida `verificar_frame.sh`
   sin depender de Pillow.
3. El oraculo es `menu.png`, 480x272, capturado del framebuffer del GE por
   PPSSPP (no una captura de ventana, no un frame del arranque). Su SHA-256 es
   el de arriba; si cambia, se regenera y se vuelve a elegir el menu.
4. Geometria: el unico ajuste es `--fit crop --crop-x 0`, que recorta las 512
   columnas del port a las 480 visibles (`x=0..479`); el oraculo no se toca y
   no se reescala nada. Las 32 columnas de mas son stride del framebuffer, no
   geometria visible. Un desplazamiento de una fila o columna mueve los bordes
   del texto y aparece en el `bbox`; no se corrige con tolerancia.
5. Umbral: `diff_frames.py --tol 8 --max-frac 0.01 --max-mean 4.0`.
   - `--tol 8` admite solo diferencias de canal por redondeo 5551/565.
   - `--max-frac 0.01` admite como maximo el 1 % de pixeles distintos.
   - `--max-mean 4.0` limita la diferencia media por canal y detecta un
     desplazamiento global pequeno que `--tol 8` ocultaria.
   - Un frame negro/uniforme no se evalua solo por pixeles: si el color
     dominante cubre >= 99,9 % o la luminancia media es < 2, devuelve 2
     ("FRAME SIN CONTENIDO") y no cuenta como aprobado.
6. Revision manual: `diff.png` no debe mostrar diferencias generalizadas (el
   frame negro deja en rojo toda la zona del menu) y `frame.ppm` debe mostrar
   el mismo menu, sin filas duplicadas ni contenido cortado. La fila del idioma
   seleccionado tiene brillo animado: una diferencia limitada a
   `x=50..429 y=106..133` es fase de animacion y se resuelve capturando el
   frame del port en la misma fase, no subiendo el umbral. Una diferencia
   fuera de esa banda es geometria o contenido.
7. La parada es el fin normal de `--run` (`scheduler: 3500000 despachos` en
   `run.out`), nunca una excepcion de memoria, instruccion no soportada o
   import sin HLE.

### Resultado actual (fallo esperado)

```text
A frame.ppm   512x272  dominante=(0,0,0) 100.0%  colores=1  luma=0.00
B menu.png    480x272  dominante=(0,0,0)  45.1%  colores=330 luma=69.44
ajuste: recorte 512x272 -> 480x272 (x=0..479)
distintos=71660/130560 (54.887%)  media=68.387  max=255  tol=8
bbox x=36..443 y=55..230 (55.0% del area)
FRAME SIN CONTENIDO (A): uniforme (100.0% del color (0, 0, 0))
salida 2
```

El 54,887 % y la media 68,387 son la diferencia real entre un frame negro y el
menu; `diff.png` marca en rojo toda la zona del menu (71.660 px, el fondo negro
coincide). La causa del fallo no es el umbral: A tiene un solo color y
luminancia 0, y el gate rechaza cualquier frame vacio. Cuando el interprete GE
dibuje la lista del menu, `diff.exit` debe ser 0 y el `bbox` debe quedar dentro
del menu.

**Autoprueba del arnes:** el mismo `menu.png` embebido en un PPM 512x272 (480
columnas utiles + 32 negras de stride) pasa con 0 pixeles (`prueba_arnes/`).
El mismo contenido reescalado 512->480 con `--fit scale` da 16,135 % y falla,
lo que confirma que el ajuste correcto es el recorte, no el reescalado. El negro
de nuestro port da 54,887 % y salida 2 en tres ejecuciones consecutivas.

Evidencia en `build/evidencia/primer_frame/`: `frame.ppm` y su SHA-256,
`run.log`, `run.out`, `verificar.log` (y `verificar.1..3.log`),
`verificar.exit`, `diff.log`, `diff.exit`, `diff.png`, `prueba_arnes/` y
`oraculo/` con sus frames, `menu.png`, `comando.txt`, `capturas.tsv`,
`eleccion.txt` y `SHA256SUMS`.

**No cuenta como terminado:** un PPM negro o de un color; que solo se haya
llamado a `sceDisplaySetFrameBuf`; un frame generado por un test o por el
presenter con VRAM sintetica; comparar contra una captura reescalada, de otra
resolucion o recortada del oraculo (solo se permite recortar el margen de
stride 512->480 del port); aprobar con `--tol 32`, `--max-frac 0.05` o
subiendo `--max-mean`; presentar sin `PES6_FRAME_OUT` y afirmar que se vio; o un
frame que solo se obtiene saltando despachos con `PES6_NO_SKIP`.

## 2. Menu navegable

**Objetivo:** desde el arranque se llega al menu, se navega con entrada real y
se vuelve al estado inicial sin reiniciar.

El host actual no expone entrada: `g_buttons`, `g_lx` y `g_ly` existen en
`sceCtrl` pero no tienen setter. El hito incluye implementar una entrada
reproducible en el host (teclado, mando o guion). Mientras no exista, el hito
no se puede aprobar.

Formato minimo del guion `PES6_INPUT_SCRIPT` (una linea por evento):

```text
<despacho> <botones_hex> <lx> <ly>
# ejemplo: a los 12.000.000 de despachos, cruz + abajo
12000000 0x4000 128 200
```

Cada evento se aplica en el limite de despacho indicado, se registra en
`stderr` como `[input] dispatch=... buttons=... lx=... ly=...` y se mantiene
hasta el siguiente evento. Los bits son los de `sceCtrl` (select 0x0001, start
0x0008, arriba 0x0010, derecha 0x0020, abajo 0x0040, izquierda 0x0080, cruz
0x4000, circulo 0x2000).

### Guion de entrada: fichero y parser

`profiles/pes6/host/input_script.{hpp,cpp}` implementa el parser del guion; el
host solo tiene que engancharlo en el punto donde escribe `g_buttons`/`g_lx`/
`g_ly` (el core sigue siendo el unico que conoce el despacho actual):

```cpp
// una vez, antes de despachar (PES6_INPUT_SCRIPT vacio o ausente -> false)
if (pes6_input_load(getenv("PES6_INPUT_SCRIPT"))) { ... }

// en cada despacho; sin guion deja buttons=0, lx=128, ly=128
pes6_input_apply(dispatch, &g_buttons, &g_lx, &g_ly);

// apoyo para el log: indice del evento activo (-1 = ninguno) y numero de eventos
int idx = pes6_input_active_index();
std::size_t total = pes6_input_event_count();
```

Reglas del fichero:

- Una linea por evento: `<despacho> <botones> <lx> <ly>`. El prefijo literal
  `dispatch` es opcional (`dispatch 12000000 0x4000 128 200` y
  `12000000 0x4000 128 200` son equivalentes).
- `#` abre comentario, de linea completa o al final.
- `despacho` y `botones` aceptan hex (`0x...`) o decimal; `lx`/`ly` van en
  0..255. `botones` se valida contra la mascara de 16 bits de `sceCtrl`.
- No hay `hold`/`release`: el evento activo es el ultimo con despacho menor o
  igual al actual y se mantiene hasta el siguiente. Si dos lineas comparten
  despacho, gana la ultima del fichero.
- Antes del primer evento el estado es de reposo (`0`, `128`, `128`). Los
  eventos se ordenan por despacho al cargar, asi que el guion no tiene que
  venir ordenado.
- Un fichero vacio, con una linea invalida (campos de mas, `lx`/`ly` fuera de
  rango) o ilegible no deja guion a medias: `pes6_input_load` devuelve `false`,
  descarta todo e informa de la linea por `stderr`.

Guion realista para el gate (11 eventos, idioma -> menu -> submenu -> vuelta):

```text
# PES6_INPUT_SCRIPT: START confirma idioma, navegacion con abajo/cruz,
# circulo vuelve al menu principal. <despacho> <botones> <lx> <ly>
12000000 0x0000 128 128   # reposo con la pantalla ya dibujada
12100000 0x0008 128 128   # START: confirmar idioma
12200000 0x0000 128 128   # soltar
12300000 0x0040 128 200   # abajo: siguiente entrada
12400000 0x0000 128 128
12500000 0x0040 128 200   # abajo otra vez
12600000 0x0000 128 128
12700000 0x4000 128 128   # cruz: entrar al submenu
12800000 0x0000 128 128
12900000 0x2000 128 128   # circulo: volver
13000000 0x0000 128 128
```

Test del parser, sin CMake (compila y ejecuta el propio repo):

```sh
g++ -std=c++20 -O1 -Wall -Wextra \
  -o build/tmp/input_script_test \
  profiles/pes6/host/input_script_test.cpp profiles/pes6/host/input_script.cpp
./build/tmp/input_script_test   # imprime "input_script_test: OK"
```

```sh
mkdir -p build/evidencia/menu
PES6_INPUT_SCRIPT=build/evidencia/menu/navegar.txt \
PES6_FRAME_OUT=build/evidencia/menu/frame.ppm \
build/all/pes6/pes6_native assets/pes6_EBOOT.ELF --run 80000000 \
  > build/evidencia/menu/run.out 2> build/evidencia/menu/run.log
```

Comprobaciones:

1. El log contiene al menos 8 lineas `[input]`, con los despachos del guion y
   los botones esperados. No vale inyectar botones por un debugger ni editar
   memoria a mano.
2. Se capturan frames en cuatro estados: titulo, menu principal, submenu y
   vuelta al menu principal. `PES6_FRAME_OUT` actual sobrescribe el fichero en
   cada presentacion, asi que se hacen cuatro ejecuciones con distinto
   presupuesto/guion y distinto `PES6_FRAME_OUT`, o se implementa un volcado
   numerado por evento. Los cuatro son PPM 512x272 validos.
3. El frame del submenu difiere del menu principal en una region acotada
   (entradas o resaltado), no en toda la pantalla. `diff_frames.py` con
   `--tol 8 --max-frac 0.05` devuelve 0 y el area del `bbox` del diff es menor
   que el 90 % del frame.
4. La vuelta al menu principal, con el mismo estado y sin animacion en curso,
   produce un frame con `diff_frames.py --tol 8 --max-frac 0.005` igual a 0
   respecto a la primera captura del menu principal. Si el fondo anima, se
   compara solo la caja del resaltado y se documenta la mascara.
5. No hay paradas no controladas: el proceso termina por `Dispatch limit` o
   por el fin del guion. No aparecen `No recompiled function`, imports sin HLE
   ni cuelgues de mas de 60 s entre eventos.
6. La navegacion es visible en la imagen: el resaltado cambia de entrada y el
   texto del submenu aparece; no basta con que el log diga que se pulso un
   boton.

Evidencia: `navegar.txt`, `run.log`, los PPM de los cuatro estados con sus
SHA-256, `diff.log`, `diff.png` y el guion de comprobacion del punto 4.

**No cuenta como terminado:** el menu se dibuja pero la entrada no tiene
efecto; saltar el menu cambiando `pc` o sembrando el destino; navegar solo con
el debugger; una unica captura; frames que solo cambian por la animacion de
fondo; o un guion que pulsa botones sin que el juego los lea.

## 3. Partido

**Objetivo:** entrar a un partido jugable desde el menu y mantener la
simulacion con reloj, jugadores y HUD.

```sh
mkdir -p build/evidencia/partido
PES6_INPUT_SCRIPT=build/evidencia/partido/kickoff.txt \
PES6_FRAME_OUT=build/evidencia/partido/frame.ppm \
PES6_MISSES=build/evidencia/partido/misses.csv \
build/all/pes6/pes6_native assets/pes6_EBOOT.ELF --run 400000000 \
  > build/evidencia/partido/run.out 2> build/evidencia/partido/run.log
```

Comprobaciones:

1. El guion elige exhibicion, equipos, dificultad y kickoff usando solo la
   entrada del punto 2.
2. El marcador y el reloj del partido son visibles y el reloj avanza al menos
   60 segundos de juego. Se capturan frames cada 1 s de simulacion (o cada
   bloque equivalente de despachos) y se anota el tiempo del HUD en cada uno.
   Como `PES6_FRAME_OUT` sobrescribe, se usan diez ejecuciones con presupuesto
   creciente y ficheros distintos, o un volcado numerado por evento.
3. Diez frames consecutivos del partido tienen SHA-256 distinto y el diff
   entre el primero y el ultimo muestra movimiento de jugadores/balon, no solo
   un contador o un cursor.
4. `misses.csv` solo contiene la cabecera `pc,last,ra,sp`, o todas sus entradas
   estan cubiertas por funciones registradas y no generan parada. Cualquier
   `No recompiled function`, instruccion no soportada o import sin HLE invalida
   la prueba.
5. Abrir y cerrar el menu de pausa durante el partido no detiene el reloj ni
   pierde el estado; al volver, el partido continua.
6. La prueba dura al menos 60 s de juego reales y no consume mas de 10 minutos
   de reloj de pared; si el presupuesto de despachos no llega, se sube el
   presupuesto y se repite, no se reduce la duracion.

Evidencia: `kickoff.txt`, `run.log`, `misses.csv`, los frames con sus SHA-256 y
tiempos del HUD, el diff primero/ultimo y una captura del marcador.

**No cuenta como terminado:** el modo demostracion o attract; un entrenamiento
sin partido; una cinematica; un unico frame de juego; un bucle que avanza el
reloj pero no dibuja jugadores; o un partido que solo dura porque se saltan
despachos.

## 4. Audio

**Objetivo:** el juego produce PCM no silencioso por su ruta real y el
dispositivo AAudio se abre.

El volcado tiene prioridad sobre el dispositivo en `audio_device.cpp`, asi que
son **dos ejecuciones independientes**:

```sh
mkdir -p build/evidencia/audio
# 1) dispositivo real: sin PES6_AUDIO_DUMP
build/all/pes6/pes6_native assets/pes6_EBOOT.ELF --run 80000000 \
  > build/evidencia/audio/run_device.out \
  2> build/evidencia/audio/run_device.log

# 2) PCM del juego: el volcado desactiva el dispositivo
PES6_AUDIO_DUMP=build/evidencia/audio/pes6.pcm \
PES6_AUDIO_DUMP_SECONDS=10 \
build/all/pes6/pes6_native assets/pes6_EBOOT.ELF --run 80000000 \
  > build/evidencia/audio/run_dump.out \
  2> build/evidencia/audio/run_dump.log
```

Comprobaciones del dispositivo:

1. `run_device.log` contiene
   `[audio] dispositivo AAudio abierto: 44100 Hz, 2 canales, s16, low-latency`
   (o la variante con `resample 44,1k` si el telefono abre a 48 kHz).
2. No aparece `[audio] AAudio error`, `no se pudo abrir el stream`,
   `AAudio write` con error ni `sin progreso`.
3. Al terminar aparece `[audio] dispositivo AAudio cerrado`.
4. La prueba se hace en el telefono, con el volumen multimedia audible; se
   anota el modelo y la version de Android. El log por si solo no demuestra
   sonido, pero las comprobaciones del PCM de abajo si demuestran que habia
   muestras.

Comprobaciones del PCM:

1. `pes6.pcm` existe, es s16le estereo a 44.100 Hz y tiene al menos 2 s
   (352.800 frames, 1.411.200 bytes). El log `[audio] dump: ... frames` cuadra
   con el tamano: `bytes == frames * 4`.
2. No es silencio: pico absoluto >= 1000 (-30 dBFS) y RMS >= 100 sobre todo el
   archivo. Ademas, al menos el 80 % de las ventanas de 100 ms tiene RMS > 0;
   un unico clic no vale.
3. No es una senal constante ni un tono de test: la energia cambia a lo largo
   del archivo (desviacion estandar del RMS por ventana > 10). Se guarda el
   script de analisis y su salida.
4. El PCM procede de la ruta del juego (`sceSasCore`/`sceAudio` llamados tras
   cargar `0_sound.afs`), no del harness sintetico de `AUDIO.md` ni de un tono
   inyectado por el host.
5. Se puede reproducir con
   `ffplay -f s16le -ar 44100 -ac 2 build/evidencia/audio/pes6.pcm` y se oye
   el efecto/voz del juego. Si solo suena ATRAC3+ silencioso, no cuenta.

Evidencia: ambos logs, `pes6.pcm`, su SHA-256, la salida del analisis (pico,
RMS, ventanas), `ffplay` o captura de pantalla del telefono y modelo/version.

**No cuenta como terminado:** PCM de todo ceros; dispositivo abierto pero sin
sink; solo el volcado; solo el dispositivo; un tono del harness; un unico
clic; o afirmar que suena sin archivo ni analisis.

## 5. Guardado

**Objetivo:** crear opciones desde el menu, cerrar el proceso, arrancar de
nuevo y cargarlas.

```sh
mkdir -p build/evidencia/guardado
rm -rf assets/ms0/PSP/SAVEDATA   # estado limpio; avisar antes de borrar
PES6_INPUT_SCRIPT=build/evidencia/guardado/guardar.txt \
build/all/pes6/pes6_native assets/pes6_EBOOT.ELF --run 80000000 \
  > build/evidencia/guardado/crear.out 2> build/evidencia/guardado/crear.log

find assets/ms0/PSP/SAVEDATA -type f -printf '%P %s\n' \
  | sort > build/evidencia/guardado/ficheros.txt
sha256sum assets/ms0/PSP/SAVEDATA/*/* \
  > build/evidencia/guardado/antes.sha256

# Proceso nuevo: cargar, sin tocar los ficheros
PES6_INPUT_SCRIPT=build/evidencia/guardado/cargar.txt \
build/all/pes6/pes6_native assets/pes6_EBOOT.ELF --run 80000000 \
  > build/evidencia/guardado/cargar.out 2> build/evidencia/guardado/cargar.log
sha256sum assets/ms0/PSP/SAVEDATA/*/* \
  > build/evidencia/guardado/despues.sha256
```

Comprobaciones:

1. `crear.log` contiene `[hle] savedata: escrito ... (<N> B)` con N > 0 y
   `[hle] savedata: PARAM.SFO (<N> B, ...)`.
2. Existe el directorio `assets/ms0/PSP/SAVEDATA/<juego><save>/` con
   `PARAM.SFO` y al menos un fichero de datos. `PARAM.SFO` empieza por
   `\0PSF`; el fichero de datos no esta vacio.
3. `cargar.log` es de un **proceso nuevo** y contiene
   `[hle] savedata: leido ... (<N> B)`, con el mismo N y el mismo contenido que
   al guardar. El juego vuelve al menu con los valores guardados visibles.
4. `antes.sha256` y `despues.sha256` son iguales: cargar no reescribe el
   guardado.
5. Se capturan frames del valor guardado y del valor cargado; el diff de la
   zona del valor es 0 (misma opcion, mismo texto) y distinto respecto al
   valor por defecto de una partida limpia.
6. Si se borra el fichero de datos y se intenta cargar, el juego informa de
   que no hay datos y no cae; el `PARAM.SFO` solo no se considera un guardado
   valido.

Evidencia: `guardar.txt`, `cargar.txt`, ambos logs, `ficheros.txt`, los dos
`sha256`, los frames antes/despues y la prueba negativa.

**No cuenta como terminado:** guardar y cargar en el mismo proceso; solo
`PARAM.SFO`; un guardado por defecto que crea el juego al arrancar; cargar sin
linea `[hle] savedata: leido`; o un directorio creado bajo `build/` en vez de
`assets/ms0`.

## 6. App Android

### 6a. Corpus en el telefono

```sh
gradle -p android assembleDebug --no-daemon
adb install -r android/app/build/outputs/apk/debug/app-debug.apk
# En la app: elegir EBOOT.ELF, unidades 8 KB, Generar.
adb logcat -d > build/evidencia/android/logcat.txt
adb shell run-as com.yotakon.pes6recomp ls -l files/generated \
  > build/evidencia/android/generated.txt
adb shell run-as com.yotakon.pes6recomp cat files/pes6_semillas_auto.csv \
  > build/evidencia/android/semillas.csv
```

Comprobaciones:

1. La app termina la generacion con el mensaje de unidades y MB, sin
   `OutOfMemoryError`, `FATAL EXCEPTION` ni cierre forzado en `logcat.txt`.
2. `files/generated/` contiene el mismo numero de unidades `.cpp` que el corpus
   vigente para esas semillas (234 unidades en la version 0.5.2; se anota el
   numero exacto y el commit). Ninguna unidad esta vacia.
3. El zip exportado tiene el mismo numero de entradas que ficheros hay en
   `files/generated/`; `unzip -l` no muestra rutas fuera de `generated/`.
   `generated.zip` y `semillas.csv` se guardan con SHA-256.
4. El recuento de semillas de la app coincide con
   `profiles/pes6/analysis/pes6_semillas_auto.csv` del commit probado; si usa
   el respaldo empaquetado, se anota y el hito no pasa hasta que coincida.
5. La generacion se repite una vez tras borrar `files/generated` y la cache de
   semillas, y vuelve a dar el mismo recuento y el mismo SHA-256 del zip
   (salvo marcas de tiempo del zip; se compara el contenido).

Evidencia: `logcat.txt`, `generated.txt`, `semillas.csv`, el zip, su SHA-256,
la lista de entradas y captura de la app con el recuento.

**No cuenta como terminado:** generar el corpus en el host y copiarlo; usar un
corpus cacheado de una version anterior; un zip vacio o con rutas absolutas;
o que la app muestre "hecho" sin ficheros.

### 6b. APK firmada y actualizable

```sh
KEYSTORE_FILE=android/keystore/pes6recomp.jks \
KEYSTORE_PASSWORD=... KEY_ALIAS=... KEY_PASSWORD=... \
gradle -p android assembleRelease --no-daemon

apksigner verify --print-certs \
  android/app/build/outputs/apk/release/app-release.apk \
  > build/evidencia/android/apksigner.txt
adb install -r android/app/build/outputs/apk/release/app-release.apk \
  > build/evidencia/android/install.txt 2>&1
adb shell dumpsys package com.yotakon.pes6recomp \
  | grep -E 'versionCode|versionName|firstInstallTime|lastUpdateTime' \
  > build/evidencia/android/paquete.txt
```

Comprobaciones:

1. `apksigner` devuelve 0 y el SHA-256 del certificado es el mismo que el de la
   version instalada. Se guarda tambien el SHA-256 del APK.
2. `versionCode` es mayor que el de la version anterior y `versionName` es el
   declarado en `android/app/build.gradle.kts`.
3. `adb install -r` termina con `Success` sobre una instalacion previa
   **release y con la misma clave**, sin desinstalar. El dispositivo es fisico,
   arm64-v8a, Android 8 o superior. Si la instalacion previa era debug, hay que
   desinstalar una vez; ese caso no demuestra la actualizacion.
4. Tras actualizar, la app abre, conserva el token y la cache de semillas, y
   puede generar o reutilizar el corpus del punto 6a.
5. La release usa el keystore de `ANDROID_KEY`/`KEYSTORE_FILE`; no se firma con
   una clave nueva ni se sube un APK debug como release.

Evidencia: APK, `sha256sum`, `apksigner.txt`, `install.txt`, `paquete.txt`,
antes/despues de `versionCode`, captura de la app actualizada y del token
conservado.

**No cuenta como terminado:** APK debug o sin firmar; instalar tras
desinstalar; un `versionCode` igual o menor; un certificado distinto
(`INSTALL_FAILED_UPDATE_INCOMPATIBLE`); o un APK que instala pero no arranca.

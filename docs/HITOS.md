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
| 1 | Primer frame | PPM 512x272 presentado y `diff_frames.py` contra el oraculo con salida 0 |
| 2 | Menu navegable | Entrada reproducible y navegacion ida/vuelta con frames distintos y retorno estable |
| 3 | Partido | Kickoff, reloj avanzando y 60 s de juego sin paradas no controladas |
| 4 | Audio | PCM de juego no silencioso y dispositivo AAudio abierto |
| 5 | Guardado | Opciones escritas, proceso reiniciado y opciones leidas |
| 6 | App Android | Corpus generado en el telefono y APK release firmada que actualiza sobre la anterior |

## 1. Primer frame

**Objetivo:** el juego llama a `sceDisplaySetFrameBuf` y el host presenta ese
framebuffer como una imagen 512x272 comparable al oraculo de PPSSPP.

**Estado 2026-12-06:** el arranque llama a `sceDisplaySetFrameBuf` (0x04044000,
512 px, formato 5551) y el Presenter Vulkan genera un PPM de 417.792 bytes con
`ok=1`. El contenido es **negro** porque las listas GE se capturan pero aun no
se ejecutan contra el renderer; falta el interprete GE (estado + vertices).

```sh
mkdir -p build/evidencia/primer_frame
PES6_PRESENT=1 \
PES6_FRAME_OUT=build/evidencia/primer_frame/frame.ppm \
build/all/pes6/pes6_native assets/pes6_EBOOT.ELF --run 50000000 \
  > build/evidencia/primer_frame/run.out \
  2> build/evidencia/primer_frame/run.log

# El oraculo deja build/ge/oracle/frame.png y las listas del GE.
tools/oraculo_ge.sh "$HOME/pes6data/ULES00476.iso" 1234 90 \
  > build/evidencia/primer_frame/oraculo.log 2>&1

python3 tools/diff_frames.py \
  build/evidencia/primer_frame/frame.ppm build/ge/oracle/frame.png \
  --tol 8 --max-frac 0.01 \
  --out build/evidencia/primer_frame/diff.png \
  > build/evidencia/primer_frame/diff.log 2>&1
echo $? > build/evidencia/primer_frame/diff.exit
```

Comprobaciones:

1. `run.log` contiene `[ge] present 512x272 swapchain=si`; no contiene
   `backend Vulkan no disponible`, `No recompiled function` ni
   `sin hilos listos`.
2. `frame.ppm` es un PPM `P6`, con cabecera `512 272` y 255 niveles. Se
   verifica sin depender de Pillow:
   `head -c 15 frame.ppm | od -An -c` y el tamano de pixeles
   `512 * 272 * 3 = 417792` bytes.
3. El PPM tiene contenido real: no es uniforme. Al menos el 10 % de los pixeles
   difiere del color dominante y el bounding box de esa diferencia cubre al
   menos el 30 % del ancho y el 20 % del alto. El script de comprobacion se
   guarda junto a la evidencia.
4. `diff.exit` vale `0`. `diff.log` no debe contener
   `tamanos distintos`; `--max-frac 0.01` es el limite de pixeles distintos por
   redondeo de color, y `--tol 8` solo admite diferencias de canal por
   conversion 565/5551. No se sube la tolerancia para que pase.
5. La geometria es la del oraculo: misma resolucion, sin reescalado, sin
   desplazamiento de una fila o columna. Un desplazamiento de un pixel mueve
   los bordes de texto y supera el 1 % de diferencia, asi que el gate 4 lo
   detecta. Revision manual de `frame.ppm` y `diff.png`: HUD/menu completo, sin
   filas duplicadas ni contenido cortado, aspecto 512:272.
6. La parada del proceso es `Dispatch limit` (o el fin normal del guion de
   entrada), nunca una excepcion de memoria, instruccion no soportada o
   import sin HLE.

Evidencia: `frame.ppm`, su `sha256sum`, `run.log`, `run.out`, `diff.log`,
`diff.exit`, `diff.png`, `oraculo.log` y el SHA-256 de
`build/ge/oracle/frame.png`.

**No cuenta como terminado:** un PPM negro o de un color; que solo se haya
llamado a `sceDisplaySetFrameBuf`; un frame generado por un test o por el
presenter con VRAM sintetica; comparar contra una captura reescalada o de otra
resolucion; aprobar con `--tol 32`, `--max-frac 0.05` o recortando la imagen;
presentar sin `PES6_FRAME_OUT` y afirmar que se vio; o un frame que solo se
obtiene saltando despachos con `PES6_NO_SKIP`.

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

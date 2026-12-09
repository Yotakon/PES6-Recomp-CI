# Audio (2026-12-05)

HLE propio de los tres modulos de audio que importa PES 6. Vive en
`profiles/pes6/host/hle_audio.cpp` (+ `hle_audio.hpp`). Para activarlo, añadir
en `pes6_install_core_hle()`:

```cpp
#include "hle_audio.hpp"
...
pes6_install_audio_hle(rt);
```

`profiles/pes6/CMakeLists.txt` ya incluye el fuente en las dos ramas del
target `pes6_native` (con y sin corpus AOT).

## Cobertura

| Modulo | NID | Implementacion |
| --- | --- | --- |
| sceAudio | 9 | Canales 0-7, reserva/release, Output*(Blocking/Panned), formato mono/estereo, volumen y longitud de bloque |
| sceSasCore | 21 | Init, Core/CoreWithMix, 32 voces VAG (PS-ADPCM) y ruido, pitch 12.12, volumen, ADSR simple/completo, key on/off, pause, end flag, envelope height |
| sceAtrac3plus | 10 | ATRAC3+ real desde RAM (`fact`+`smpl`), 2048 frames por bloque, loop y modo silencio de reserva |

### sceAudio

- `sceAudioChReserve`: canal -1 = primer libre; `sampleCount` alineado a 64 y
  <= 65536-64; formato 0 estereo / 1 mono.
- `OutputBlocking` y `OutputPannedBlocking` entregan el bloque al sink de host
  de forma sincrona y devuelven `sampleCount`. `OutputPanned` hace lo mismo sin
  bloquear.
- Volumen 0x8000 = unidad; se recorta a s16 despues de escalar.
- El bloque se consume entero en la llamada, asi que `GetChannelRestLength`
  devuelve 0. Un sink real debe bloquear si quiere marcar el ritmo de 44,1 kHz.

### sceSasCore

- Grain 0x40-0x800, multiplo de 0x20; salida estereo s16 de `grain` frames.
- VAG: bloques de 16 B / 28 muestras, tabla de predictores PS-ADPCM, flags
  6 (loop start), 3 (loop end) y 7 (fin). `SetVoice` recibe la direccion del
  cuerpo ADPCM (sin cabecera) y su tamano en bytes.
- Resampling lineal con `pitch` 12.12 (0x1000 = 1.0, max 0x4000).
- Envolvente de 30 bits (`0x40000000` = altura maxima) con las curvas
  linear/exponential/direct de la hardware. `SetSimpleADSR` usa los mismos
  rates que PPSSPP para `ADSREnv1`/`ADSREnv2`.
- Mezcla 32 voces en un buffer int32 y recorta a s16. `WithMix` escala el buffer
  de entrada por los volumenes globales y suma la mezcla.
- Sin reverb: `RevType/RevParam/RevVON/RevEVOL` validan y guardan, pero el
  efecto wet no se procesa todavia (dry only).

### sceAtrac3plus

`DecodeData` produce PCM real desde 2026-12-06. El decoder es el
`ext/at3_standalone` de PPSSPP (ATRAC3/ATRAC3+ de FFmpeg, LGPL-2.1+),
vendorizado en `third_party/at3_standalone`; el wrapper esta en
`profiles/pes6/host/atrac_decoder.{hpp,cpp}`.

- `SetDataAndGetID` parsea el RIFF del buffer del guest y solo abre el decoder
  si es ATRAC3+ (`WAVE_FORMAT_EXTENSIBLE` con el GUID de Sony) o ATRAC3 (fmt
  `0x270`, con su extradata), mono o estereo, a 44100 Hz y con cualquier
  `block_align` hasta 2048 (el formato de `assets/0_sound.afs` es ATRAC3+
  estereo con bloques de 744 B). La salida es siempre estereo s16 (el mono se
  duplica). Cualquier otro flujo conserva el comportamiento anterior:
  `samples=0`, `end=1`.
- El chunk `data` se decodifica **in situ**: no se copia el stream. Cada bloque
  de 744 B produce 2048 frames s16 estereotrados (planar float del decoder,
  convertido y entrelazado).
- `fact.dwSampleLength` limita las muestras validas y `fact[1]` es el retardo
  del codificador. El primer sample valido es `0x170 + fact[1]`; por eso el
  primer `DecodeData` tras `SetData` puede devolver **menos de 2048** frames
  (p. ej. 71 con el primer stream de `0_sound.afs`) y el ultimo tambien.
  Es el mismo comportamiento que PPSSPP/reference hardware.
- `smpl` aporta el loop; `SetLoopNum` lo activa (0 = sin loop, -1 = infinito,
  >0 = repeticiones). Al saltar se decodifica un bloque anterior y se descarta
  para cebar el solapamiento MDCT/IPQF.
- `GetRemainFrame` devuelve `0xFFFFFFFF` (`ALL_DATA_LOADED`) mientras el stream
  esta abierto, igual que PPSSPP. `GetStreamDataInfo` devuelve
  `writableBytes=0` y `AddStreamData` `0x80630009` si se intenta anadir datos:
  la pista entera esta en RAM.
- Un bloque corrupto entrega silencio y la reproduccion continua; no se corta
  la pista.
- Limitacion: se asume el modo "fichero entero en memoria", que es lo que hace
  PES 6 con `sceAtracSetDataAndGetID`. No hay soporte de buffer circular con
  `AddStreamData` real (ATRAC3 y ATRAC3+ se decodifican desde el fichero entero en memoria).

## Sink de host y volcado PCM

```cpp
void my_sink(const std::int16_t *frames, std::size_t count,
             std::uint32_t rate, void *user) {
    // frames = count * 2 s16 entrelazados (L,R,L,R...), rate = 44100
}
pes6_audio_set_sink(my_sink, nullptr);
```

Sin sink, `PES6_AUDIO_DUMP=<ruta>` vuelca PCM crudo s16le 44.100 Hz estereo
(limite por defecto 60 s, configurable con `PES6_AUDIO_DUMP_SECONDS`). Al
cerrar (o con `atexit`) imprime `frames`, duracion, `pico` y `rms`, asi que un
volcado de silencio (`pico=0`) se detecta sin analizar el fichero. Se puede
escuchar en el PC con:

```sh
ffplay -f s16le -ar 44100 -ac 2 pes6.pcm
```

`PES6_AUDIO_LOG=N` imprime las primeras N llamadas de inicializacion.

### Dispositivo real (Android/AAudio)

El binario Android (NDK, API 29) enlaza `aaudio` y `main.cpp` abre un stream de
salida antes de ejecutar el juego:

- PCM s16 estereo a 44.100 Hz; si el dispositivo solo ofrece otra frecuencia
  (48 kHz), el sink remuestrea con interpolacion lineal y mantiene el estado
  entre bloques.
- `AAudioStream_write` bloqueante: cuando la cola del dispositivo esta llena,
  la llamada espera y marca el ritmo real del juego. No hay hilo de audio
  adicional.
- `PES6_AUDIO_DEVICE=0` desactiva el dispositivo. Si `PES6_AUDIO_DUMP` esta
  definido, el volcado tiene prioridad sobre el dispositivo.
- `PES6_AUDIO_BUFFER=<frames>` cambia la capacidad del stream (256-16384; por
  defecto 4096). Un valor mayor absorbe mejor las pausas del emulador
  cooperativo; uno menor reduce latencia.
- `PES6_AUDIO_LOW_LATENCY=1` pide `AAUDIO_PERFORMANCE_MODE_LOW_LATENCY`. Solo
  para probar latencia: en el moto g el modo estandar es mas estable.
- `PES6_AUDIO_STATS=1` imprime cada 5 s `frames`, `pico`, `rms` y
  `descartes` del sink real. Separa "el juego no emite audio" (frames=0 o
  pico=0) de "AAudio descarta bloques" (descartes>0). Al cerrar el stream
  siempre sale un resumen (`[audio] resumen del dispositivo: ...`).
- Si AAudio no abre el stream, el HLE sigue funcionando sin salida (o con el
  volcado) en vez de abortar.

En el build NDK (API 29) y en Termux aarch64 (solo `audio_device.cpp` se
compila con `--target=aarch64-linux-android29`) AAudio queda activo. En otros
hosts sin API 26 `audio_device.cpp` compila a un stub; la deteccion la hace
CMake con `PES6_HAVE_AAUDIO`.

## Verificacion

Se probo con un harness fuera del repo que registra el HLE en un `Runtime`
vacio: `SasInit` -> `SetVoice` con un bloque VAG sintetico -> `SetSimpleADSR` ->
`SetVolume` -> `SetPitch` -> `SetKeyOn` -> `__sceSasCoreWithMix` produce PCM no
nulo, y `sceAudioChReserve` + `OutputBlocking` entrega exactamente 256 frames al
sink. El fuente compila sin avisos con `-Wall -Wextra`.

La ruta AAudio se probo en el dispositivo con un tono de 440 Hz: el stream abre
a 44.100 Hz, escribe los bloques y cierra sin errores. El binario integrado
(`build/all`) abre y cierra el dispositivo correctamente. En una pasada de 30 M
despachos el arranque abre `0_sound.afs` pero todavia no llega a `sceSasInit`
ni a `sceAudioOutput*`; el primer frame audible del juego queda pendiente.

## Pendiente

1. Ejecutar el juego con `PES6_AUDIO_LOG=20` y confirmar el primer frame audible;
   medir latencia/underruns y ajustar la capacidad del stream si hace falta.
2. Probar en el juego el ATRAC3+ real (musica de `0_sound.afs`): primer frame,
   loop con `smpl` y transiciones entre pistas.
3. Reverb/wet de SAS y ruido con frecuencia real.
4. Confirmar en el juego los valores de `sceSasInit` y el primer frame de audio.

## Bloqueo del sink y ritmo (2026-12-06)

`AAudioStream_write` con timeout de 1 s bloqueaba al hilo del host dentro del
emulador cooperativo: se midieron slices de **20 s** en el hilo de audio (50.000
despachos) y de **50 s** en el hilo `At3 Sound Thread`. Correcciones:

- la escritura a AAudio es **no bloqueante** (timeout 0; si la cola esta llena
  se descarta el bloque y se registra el aviso);
- las variantes `sceAudioOutput*Blocking` duermen al **hilo del guest**
  (`pes6_delay_us`, frames/44100), no al host;
- `PES6_TIME_SCALE=N` acelera el reloj emulado para depurar el arranque;
- `PES6_SKIP_AT3=1` omite el hilo At3; ya **no es necesario**: con `-O2` en
  las unidades calientes del corpus (99, 93, 15) el slice de 5.000 despachos
  del hilo At3 baja de 2.696 ms a ~145 ms (18x) y el arranque completo de
  3,5 M despachos tarda 27 s sin saltar ningun hilo.

Con esto el arranque llega a `sceDisplaySetFrameBuf` (0x04044000, 512 px,
formato 1) en ~2,3 M despachos.

## ATRAC3+ real (2026-12-06)

### Formato de `0_sound.afs`

Los streams medidos son RIFF WAVE con `fmt` de 52 B:
`wFormatTag=0xFFFE` (WAVE_FORMAT_EXTENSIBLE) y el GUID de Sony
`KSDATAFORMAT_SUBTYPE_ATRAC3PLUS` en `fmt+24`
(`BF AA 23 E9 58 CB 71 44 A1 19 FF FA 01 E4 CE 62`), 2 canales,
44100 Hz, `nBlockAlign=744`, `fact` de 8 B (`dwSampleLength` + retardo) y
`smpl` de 60 B (primer loop). `data` es multiplo de 744:
`bloques = data_size / 744` y cada bloque decodifica 2048 frames.
`dwSampleLength` suele ser menor que `bloques*2048`: los bloques de mas son el
cebado del codificador (retardo `0x170 + fact[1]`) y el redondeo final.

Ejemplo (primer stream de `assets/0_sound.afs`, en el offset 32768):
3492336 B de datos = 4694 bloques = 9.613.312 muestras decodificadas,
`fact=(9609216, 3657)`, primer sample valido 4025 y loop
`[3643459, 8935423)` en coordenadas decodificadas.

### Wrapper (`profiles/pes6/host/atrac_decoder.*`)

- `bool atrac::parse_stream(const uint8_t*, size_t, StreamInfo&)`: valida el
  RIFF y extrae `data_offset`, bloques, `fact`, `smpl` y `riff_size`.
- `atrac::Stream`: posee `ATRAC3PContext`. `open()`, `close()`, `info()`,
  `set_loop_count()`, `samples_remaining()`, `blocks_remaining()`,
  `finished()` y `decode()` (hasta 2048 frames s16 entrelazados por llamada).
  `decode()` recibe el puntero al chunk `data` en cada llamada, asi que el HLE
  resuelve la direccion del guest sin copiar el stream.
- El wrapper replica el estado de playback de PPSSPP (`AtracCtx2`):
  `decode_pos`, cursor de bloque, frames de cebado y contador de loops.

### Licencia

`third_party/at3_standalone` es LGPL-2.1-or-later (FFmpeg via PPSSPP). Ver
`third_party/at3_standalone/THIRD_PARTY.md` para origen, fecha, lista de
ficheros y los tres cambios locales (`mem.cpp`, `compat.cpp`,
`ppsspp_config.h`). El resto del port sigue siendo MIT; el componente se puede
reemplazar porque su fuente esta en el repositorio.

### Limitaciones

- ATRAC3 (1024 muestras por bloque, retardo 0x45) y ATRAC3+ (2048, retardo
  0x170), mono o estereo, 44100 Hz, `block_align` 1-2048. Lo demas cae al modo
  silencio. Los caminos ATRAC3 y mono no se han probado con audio real.
- Se asume que `DataAndGetID` recibe el fichero completo (estado
  `ALL_DATA_LOADED`). No se implementa el buffer circular de streaming, el
  segundo buffer ni `sceAtracLowLevelDecode`.
- `GetRemainFrame` devuelve `0xFFFFFFFF` en vez del numero exacto de frames:
  es el valor de PPSSPP/hardware para "toda la pista en memoria".
- El primer y el ultimo `DecodeData` pueden devolver menos de 2048 frames
  (retardo y redondeo de `fact`); el juego ya debe manejar `samples < 2048`.
- La decodificacion es secuencial en el hilo que llama al HLE (el hilo At3).
  Coste medido pendiente en el dispositivo; el decoder trae tablas VLC
  estaticas (~0,6 MB de BSS) que se inicializan una sola vez.

## Como lo hace PPSSPP (revision 2026-12-08)

Revisado el codigo actual de PPSSPP (`Core/HLE/sceAudio.cpp`,
`Core/HLE/__sceAudio.cpp`, `Core/HLE/sceSas.cpp`). Resumen del modelo:

### Mezclador y ritmo

- **Modelo DMA, no de copia**: `sceAudioOutput*` solo guarda el puntero del
  guest (`sampleAddress`) y devuelve. El mezclador es un evento de
  `CoreTiming` cada `hwBlockSize = 64` muestras (`audioIntervalCycles`, ~1,45
  ms) que **lee 64 muestras directamente de la RAM del guest** y las suma en
  un buffer `s32` (`mixBuffer`). No hay copia al entregar el buffer.
- **Empuja siempre**: `System_AudioPushSamples(mixBuffer, 64, ...)` en cada
  tick, aunque todo este en silencio. El backend (AAudio/OpenSL/SDL) tiene su
  propio resampler asincrono y descarta si va sobrado; nunca bloquea al
  emulador.
- **Volumen**: `(s64)sample * vol >> 15` (0x8000 = unidad); se acumula a 32
  bits y se recorta **una vez** al final. Mono se expande a L/R aplicando el
  volumen de cada lado.
- **Un buffer por canal**: si ya hay uno sonando, `sceAudioOutput` devuelve
  `SCE_ERROR_AUDIO_CHANNEL_BUSY (0x80260004)`; `*Blocking` aparca el hilo
  (`WAITTYPE_AUDIOCHANNEL`) y reintenta cuando el anterior termina. Un segundo
  hilo bloqueado recibe BUSY (el driver solo tiene un "waiting flag").
- `sceAudioGetChannelRestLen/Length` devuelven muestras restantes (+ el buffer
  en espera si hay hilo bloqueado).
- `sceAudioChRelease` solo quita la reserva: el buffer en vuelo termina. Un
  canal solo cuenta como libre para `ChReserve(-1)` cuando no esta reservado
  **y** ha terminado (busqueda de 7 hacia abajo).
- `ChangeChannelConfig`/`SetChannelDataLen` devuelven BUSY con audio sonando.
- Canal 8 (`sceAudioOutput2`/`sceAudioSRC`) es aparte: dos buffers, remuestreo
  con interpolacion de 15 bits y "completions". Tambien existen
  `sceAudioOneshotOutput` y `sceAudioRouting*`.
- `sceAudioSetFrequency` acepta 44.100 y 48.000.

### SAS

- `sceSasCore` es un HLE fino sobre `HW/SasAudio.cpp` (`SasInstance`), con
  hilo propio opcional (`bSeparateSASThread`) y retardo de Media Engine
  (`MEScheduleJob`) para simular el coste de mezclar.
- `sceSasInit`: grain 0x40-0x800 multiplo de 0x20, 32 voces, outputMode 0/1,
  solo 44.100 Hz. Soporta VAG, PCM, ruido, ATRAC3 en voces, ADSR y reverb.

### Que usa PES 6 de todo eso

Importa **solo 9 NID de sceAudio** (`ChReserve`, `ChRelease`, `OutputBlocking`,
`OutputPanned`, `OutputPannedBlocking`, `SetChannelDataLen`,
`ChangeChannelConfig`, `ChangeChannelVolume`, `GetChannelRestLength`), los 10
de `sceAtrac3plus` y los de `sceMpeg*`. **No importa `sceSasCore`**: la musica
y los efectos salen de ATRAC decodificado a RAM y entregado por `sceAudio`,
asi que el HLE de SAS no interviene en este juego.

### Ajustes aplicados en el port (2026-12-08)

- `AudioChannel::end_us`: un solo buffer por canal; el canal esta ocupado
  mientras dura (`frames / 44100`). `sceAudioOutput` devuelve
  `0x80260004` si esta ocupado y las `*Blocking` esperan con
  `pes6_delay_us` (yield cooperativo) en vez de dormir siempre el buffer
  completo. En regimen estable el ritmo es el mismo, pero el primer buffer
  tras un silencio arranca al instante, como en hardware.
- `GetChannelRestLength/RestLen` devuelven los frames restantes (antes 0).
- `sceAudioChReserve(-1)` busca de 7 hacia abajo y exige canal terminado.
- `sceAudioChRelease` no cancela el buffer en vuelo.
- `SetChannelDataLen` y `ChangeChannelConfig` devuelven BUSY con audio sonando.
- Volumen de canal con `(s64)sample * vol >> 15` (antes `/ 0x8000`, que trunca
  hacia cero y difiere 1 LSB en muestras negativas).
- Nuevos NID: `sceAudioOutput` (0x8C1009B2) y `sceAudioGetChannelRestLen`
  (0xE9D97901) por paridad con PPSSPP (PES 6 no los importa).

### Diferencias que quedan (a proposito)

- Seguimos copiando el buffer al entregarlo y empujando un bloque del tamano
  que pide el juego, no 64 muestras por tick. Un juego que reescriba el buffer
  justo despues del `*Blocking` (patron de Prince of Persia) no se reproduce
  fielmente; PES 6 no lo hace.
- Sin `sceAudioOutput2`/`sceAudioSRC`, `OneshotOutput`, `Routing` ni
  `SetFrequency`: no los importa PES 6.
- Si el guest deja de llamar a `sceAudioOutput*` no se empuja silencio
  (PPSSPP si). Solo afecta a underruns del dispositivo, no al contenido.

## Diagnostico del silencio en el port (2026-12-08)

Con el arranque actual (hasta el paron de `user_main`) el juego **no produce
audio que reproducir**. Traza real (`PES6_AUDIO_LOG=60`, 20 M despachos):

| Hecho | Dato |
| --- | --- |
| `sceAudioChReserve` | canales 7 (448), 6 (256), 5 (256), 4 (256) |
| `sceSasInit` | `0x08AA4B80`, grain 256, 32 voces, 44100 Hz |
| `__sceSasCore` / `SetVoice` / `SetKeyOn` | 0 llamadas |
| `sceAtracSetDataAndGetID` / `DecodeData` | 0 llamadas |
| `0_sound.afs` | abierto (fd=4), sin peticiones de stream |
| `sceAudioOutput*Blocking` | 300+ bloques de 256 frames, **todos pico=0** |

El hilo de sonido (uid 4096) se queda en un bucle `wait/signal` del semaforo
12289 esperando trabajo, y el principal sigue parado en `0x0880CDE4`. El HLE de
audio entrega correctamente el silencio que le manda el juego; el sink y AAudio
no son la causa. El primer sintoma de que el arranque llega al sonido sera una
llamada a `AtracSetDataAndGetID` y `[audio] out ... pico>0`.

Para validar el camino de musica sin depender del arranque esta
`tools/atrac_test.cpp` (tambien en `ctest`): decodifica el stream 0 de
`assets/0_sound.afs` con el mismo decoder del HLE y publica frames, pico y RMS.

### Camino de musica validado (mismo dia)

`tools/atrac_test.cpp` decodifica un stream real del contenedor del juego con
el mismo wrapper del HLE (`profiles/pes6/host/atrac_decoder.cpp`). Resultado con
`assets/0_sound.afs`, stream 0:

```
... contenedor propio, stream RIFF 0 en 32768 (3492500 B)
ATRAC3+ 44100 Hz 2 ch, bloque 744 B, 4694 bloques, 9609216 muestras
decodificado: 6215 frames (0.14 s), pico=27179, rms=5897.8
atrac_test OK
```

Es decir: **la decodificacion ATRAC3+ y el camino hasta PCM funcionan**. El
contenedor de `0_sound.afs` de PES 6 no es un AFS estandar (la cabecera de
0x8000 son descriptores y los streams son RIFF concatenados), por eso la
herramienta localiza los RIFF recorriendo el fichero. La prueba esta en
`ctest` (`atrac_test`, 0,03 s).

Conclusion del silencio: el juego no llega a pedir ningun stream; el audio del
port dependera de desbloquear el arranque, no del HLE ni del decodificador.

## Codec ATRAC3+: revision y validacion (2026-12-08)

### Referencia independiente

Se extrajo el stream 0 de `assets/0_sound.afs` (RIFF en el offset 32768,
3.492.500 B, ATRAC3+ estereo 44.100 Hz, 744 B/bloque) y se decodifico con
`ffmpeg` (decoder `atrac3p`) y con nuestro wrapper
(`tools/atrac_test --out`). Comparacion de 20.000 muestras:

| Metrica | Valor |
| --- | --- |
| Alineacion | `ours[i] = ffmpeg[i + 4025]` |
| 4025 | `0x170 + fact[1] (3657)` = primer sample valido |
| Correlacion | **1,000000** |
| Diferencia media | 0,69 (redondeo float->s16) |
| Diferencia maxima | 2 |

Es decir: el decodificador y el manejo del retardo/cebado son correctos; la
unica diferencia es el redondeo `32767` vs `32768` de la conversion a s16 (el
mismo criterio que PPSSPP).

### Audio del PMF (pelicula)

`tools/pmf_audio_test assets/pes6.pmf` (en `ctest`) extrae los bloques del
PSMF y los decodifica con el mismo camino del HLE:

```
bloques ATRAC3+: 1941 de 744 B, 2698 AU de video
PCM: 3974800 frames (90.13 s), video 90.02 s, pico=32767, rms=8338.2, estereo 99.8 %
```

- Duracion de audio y video cuadra (0,11 s de diferencia, el audio cierra un
  poco despues).
- 99,8 % de las muestras tienen L != R: es estereo real, no mono duplicado.
- `pico=32767` es el recorte de la conversion float->s16 (el stream llega a
  fondo de escala); ffmpeg da el mismo pico sobre los mismos bloques.

### Fallo corregido

`atrac::Stream::operator=(Stream &&)` no copiaba `decoder3_`: mover un stream
**ATRAC3** (no ATRAC3+) dejaba el decodificador a nulo y el stream inservible.
PES 6 solo usa ATRAC3+ (0_sound y PMF), pero se corrige igualmente. El
constructor de movimiento ya lo hacia bien.

### Sincronia A/V

El HLE entrega PTS sinteticos: video `90000 + frame*3003` (29,97 fps) y audio
`90000 + AU*2048*90000/44100`. Ambos avanzan en tiempo real (33,4 y 46,4 ms
por AU), que es lo que compara el juego. El primer sample valido del ATRAC3+
se descarta (`0x170 + fact[1]`), asi que el audio no arranca adelantado.

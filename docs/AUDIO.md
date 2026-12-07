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
(limite por defecto 60 s, configurable con `PES6_AUDIO_DUMP_SECONDS`). Se puede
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

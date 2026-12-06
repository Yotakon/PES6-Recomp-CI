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
| sceAtrac3plus | 10 | Estado de ID, buffer y streaming; `DecodeData` devuelve silencio y end flag |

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

No hay decoder ATRAC3+ en el repo. Se mantiene el estado del ID, el buffer de
streaming (`GetStreamDataInfo`, `AddStreamData`, `GetRemainFrame`), loop y
segundo buffer, y `DecodeData` escribe `samples=0`, `end=1` para que el juego
termine la pista en vez de esperar datos. La musica suena en silencio hasta
integrar un decoder (ffmpeg/libatrac o un port propio).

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
2. Decoder ATRAC3+ (stereo, loop y streaming) y su integracion con
   `sceAtracDecodeData`.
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

# at3_standalone (ATRAC3 / ATRAC3+)

## Origen

- Proyecto: PPSSPP, directorio `ext/at3_standalone/`.
- Repositorio: <https://github.com/hrydgard/ppsspp/tree/master/ext/at3_standalone>
- Fecha de descarga: 2026-12-06.
- Los ficheros se descargaron de
  `https://raw.githubusercontent.com/hrydgard/ppsspp/master/ext/at3_standalone/<fichero>`
  sin cambios salvo los indicados abajo.

El codigo original es el decoder ATRAC3/ATRAC3+ de FFmpeg extraido por PPSSPP
para usarse sin libavformat/libavcodec. `README.txt` es el original del
directorio.

## Licencia

GNU Lesser General Public License, version 2.1 o posterior
(LGPL-2.1-or-later). Cada fichero conserva su cabecera de copyright de FFmpeg
(Maxim Poliakovski, Benjamin Larsson, Michael Niedermayer y otros).

Este directorio es un componente separado del resto del port, que es MIT. Al
enlazarse estaticamente, la distribucion debe permitir reemplazar este
componente (el fuente completo esta en este repositorio).

## Ficheros vendorizados

Cabeceras y fuentes del decoder tal cual:

- `README.txt`
- `aac_defines.h`
- `at3_decoders.h`
- `atrac.cpp`, `atrac.h`
- `atrac3.cpp`, `atrac3data.h`
- `atrac3plus.cpp`, `atrac3plus.h`, `atrac3plus_data.h`
- `atrac3plusdec.cpp`
- `atrac3plusdsp.cpp`
- `fft.cpp`, `fft.h`
- `float_dsp.h`
- `get_bits.cpp`, `get_bits.h`
- `intreadwrite.h`
- `mem.cpp`, `mem.h`
- `compat.cpp`, `compat.h`

## Cambios locales (minimos)

PPSSPP tiene estos dos ficheros atados a su infraestructura; se sustituyeron
solo esas dependencias:

1. `mem.cpp`: `Common/MemoryUtil.h` (`AllocateAlignedMemory` /
   `FreeAlignedMemory`) se reemplaza por `posix_memalign(..., 32, size)` y
   `free()`, manteniendo la alineacion de 32 bytes que exige el decoder.
   Se anaden `av_realloc` / `av_realloc_f` (declaradas en `mem.h` y no usadas
   por el decoder) para que la cabecera sea autoconsistente.
2. `compat.cpp`: `Common/Log.h` se reemplaza por `vfprintf(stderr, ...)`,
   silenciado salvo que `PES6_ATRAC_LOG` sea > 0. La firma de `av_log` no
   cambia.

Se anade ademas:

3. `ppsspp_config.h`: shim propio con solo las macros `PPSSPP_ARCH()` que usa
   `atrac3plusdsp.cpp` para elegir SSE2/NEON. No es el `ppsspp_config.h`
   completo de PPSSPP (que no forma parte de `ext/at3_standalone`).

`at3_decoders.h` define la API publica:

```c
ATRAC3PContext *atrac3p_alloc(int channels, int *block_align);
void atrac3p_free(ATRAC3PContext *ctx);
void atrac3p_flush_buffers(ATRAC3PContext *ctx);
int atrac3p_decode_frame(ATRAC3PContext *ctx, float *out_data[2],
                         int *nb_samples, const uint8_t *buf, int buf_size);
```

`atrac3p_decode_frame` escribe dos planos `float` en `[-1, 1]` de 2048
muestras cada uno y devuelve los bytes consumidos (el `block_align`).

## Integracion en el build

No se copia el `CMakeLists.txt` de PPSSPP (crea una libreria estatica propia y
asume la configuracion de PPSSPP). El perfil PES 6 puede anadir las nueve
fuentes directamente al ejecutable:

```cmake
list(APPEND PES6_AT3_SOURCES
    "${CMAKE_SOURCE_DIR}/third_party/at3_standalone/atrac.cpp"
    "${CMAKE_SOURCE_DIR}/third_party/at3_standalone/atrac3.cpp"
    "${CMAKE_SOURCE_DIR}/third_party/at3_standalone/atrac3plus.cpp"
    "${CMAKE_SOURCE_DIR}/third_party/at3_standalone/atrac3plusdec.cpp"
    "${CMAKE_SOURCE_DIR}/third_party/at3_standalone/atrac3plusdsp.cpp"
    "${CMAKE_SOURCE_DIR}/third_party/at3_standalone/get_bits.cpp"
    "${CMAKE_SOURCE_DIR}/third_party/at3_standalone/compat.cpp"
    "${CMAKE_SOURCE_DIR}/third_party/at3_standalone/fft.cpp"
    "${CMAKE_SOURCE_DIR}/third_party/at3_standalone/mem.cpp")
```

El wrapper `profiles/pes6/host/atrac_decoder.cpp` incluye
`at3_decoders.h` por ruta relativa, asi que no hace falta anadir este
directorio a `target_include_directories`.

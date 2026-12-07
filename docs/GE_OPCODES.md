# Opcodes del GE en PES 6

Regla confirmada (ver `HALLAZGOS.md`): cada comando es **una palabra**,
`opcode = palabra >> 24`, `inmediato = palabra & 0x00FFFFFF`.

Control de flujo medido (corrige la tabla anterior de este documento): `0x08`
JUMP, `0x0A` CALL, `0x0B` RET, `0x0C` END y `0x0F` FINISH. `0x0D` aparece en la
tabla de comandos del reset sin semantica confirmada.

La columna de evidencia cita el codigo generado del propio juego
(`profiles/pes6/generated/`) o las capturas (`PES6_GE_DUMP`, oraculo PPSSPP).

| Opcode | Nombre | Significado | Evidencia |
| --- | --- | --- | --- |
| `0x01` | `vaddr` | Direccion de vertices (`VADDR`) | El raster resuelve `0x08xxxxxx`/`0x04xxxxxx` y lee `count` vertices |
| `0x02` | `iaddr` | Direccion de indices (`IADDR`) | Solo con VTYPE indexado |
| `0x04` | `prim` | Primitiva: bits 16-18 tipo, bits 0-15 vertices | `0x04060010` = tipo 6 (rectangulos), 16 vertices = 192 B con stride 12 |
| `0x08` | `jump` | Salto a otra direccion de la lista (no vuelve) | `0x9D7988` salta sobre el bloque de vertices; la sublista termina en `0F`/`0C` |
| `0x0A` | `call` | Llamada a sublista | Sin casos en las listas del arranque |
| `0x0B` | `ret` | Retorno de sublista | Sin casos en las listas del arranque |
| `0x0C` | `end` | Fin de lista | Terminador de las listas reales |
| `0x0F` | `finish` | Fin de ejecucion de la lista (antes de `0x0C`) | `0x0F000000` precede a `0x0C000000` en la sublista real |
| `0x10` | `base` | Parte alta de las direcciones | `0x10080000` antes de `0x08` y `0x01` |
| `0x12` | `vtype` | Formato de vertice | `0x0080011C` (identica en boot y oraculo): through, color 8888, posicion s16 |
| `0x9C` | `fbp` | Puntero del framebuffer (24 bits bajos) | Registros FBP/FBW/ZBP/ZBW; `ge_hle` los usa como framebuffer de prueba |
| `0x9D` | `fbw` | Ancho del framebuffer y nibble alto de FBP | idem |
| `0x9E` | `zbp` | Puntero del buffer de profundidad | idem |
| `0x9F` | `zbw` | Ancho del buffer de profundidad | idem |
| `0xD2` | `fpsm` | Formato de pixel del framebuffer (bits 0-1) | `ge_hle.cpp` lo lee como `regs[0xD2] & 3` |
| `0xD3` | `mode_d3` | Modo empaquetado: bit 0 fijo y campos en bits 8-10 | `0xD3000701` en la sublista del arranque; semantica por confirmar |
| `0xE2`-`0xE5` | `dith0`-`dith3` | Matriz de dither (**no** colores) | Corregido en `HALLAZGOS.md` (paso 3); la heuristica RGBA4444 se elimino |
| `0x00` | `cmd_00` | Desconocido con carga util | 5,9 % de los comandos, inmediatos `0x40`, `0x80`, `0xC0`... |

Texturas, segun `HALLAZGOS.md` (paso 3): `0xA0`-`0xA7` TBP0-7, `0xA8`-`0xAF`
TBW0-7, `0xB8`-`0xBF` TSIZE0-7, `0xC2` TMODE, `0xC3` TPSM, `0xC5` CMODE,
`0xB0`/`0xB1` CBP/CBPH, `0xC7` TWRAP, `0x48`-`0x4B` escala/offset de UV.

## Catalogo medido (2026-12-06)

`tools/ge_opcodes.py DIR...` recorre los volcados y saca, por opcode: veces,
listas en que aparece, valores distintos, rango de inmediatos y si el inmediato
es un float de 24 bits. `--check` valida terminadores y avisa si un par
`0x9C`/`0x9D` no va seguido (puede pasar al muestrear un buffer a medio
reescribir).

Con las listas actuales (reset 222 palabras, boot 55 y las dos del oraculo):

- **223 opcodes** distintos, **todos de una palabra**.
- Floats de 24 bits detectados en `0x48`, `0x49` y `0x5B`.
- `0x08` solo aparece con inmediatos tipo direccion (`0x9D0000`..`0x9D7988`).
- Del reset de estado, **201 de 222 opcodes siguen sin papel asignado**; el
  tamano esta confirmado, el registro no.

`src/ge/ge_opcodes.*` es la tabla unica (nombre, tamano y papel) que usan
`ge_decode` y, mas adelante, el renderer. Los opcodes sin evidencia caen en
`Unknown` con tamano 1, que es lo correcto para todas las listas volcadas.

**Nota:** `ge_opcodes.cpp`, `ge_decode.cpp` y `ge_state.cpp` aun conservan los
nombres antiguos (`0x0C` finish, `0x0F` ret, `0xE2`-`0xE5` color); esta tabla es
la vigente y el codigo debe alinearse con ella.

## Pendiente

- Semantica de `0x00` y de los registros de estado `0x42`, `0x46`, `0x4C`,
  `0x4D`, `0x36`, `0x53`, `0x5B`.
- El `0xD3` del menu (`0xD3000701`) y el `0x10` constante (`0x080000`) definen el
  modo de pantalla: hay que fijarlos antes de dibujar el primer frame.
- Matrices de transformacion, blending y depth: no implementados.

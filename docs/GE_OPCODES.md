# Opcodes del GE en PES 6

Regla confirmada (ver `HALLAZGOS.md`): cada comando es **una palabra**,
`opcode = palabra >> 24`, `inmediato = palabra & 0x00FFFFFF`. Terminadores
`0x0C` (finish) y `0x0D` (end); `0x0F` es `ret`.

La columna de evidencia cita el codigo generado del propio juego
(`profiles/pes6/generated/`) o las capturas (`PES6_GE_DUMP`, oraculo PPSSPP).

| Opcode | Nombre | Significado | Evidencia |
| --- | --- | --- | --- |
| `0x08` | `call` | Salto a sublista; el inmediato es la direccion sin el byte alto | `0x9D797C` → `0x089D797C`; `0x9D7988` contiene la sublista de 8 palabras |
| `0x0C` | `finish` | Fin de lista | Cuatro listas reales terminan aqui |
| `0x0D` | `end` | Fin con interrupcion | Tabla de comandos del reset |
| `0x0F` | `ret` | Retorno de sublista | Aparece antes del finish en listas con `call` |
| `0x9C` | `addr28_hi` | Nibble alto de una direccion de 28 bits | `0x9C000000 \| ((x>>24 & 0xF)<<16) \| y` (unit_0191) |
| `0x9D` | `addr28_lo` | 24 bits bajos de esa direccion | `0x9D000000 \| (x & 0xFFFFFF)` (unit_0191) |
| `0x9E` | `addr_lo24` | 24 bits bajos de una direccion en unidades de 256 B | `0x9E000000 \| (a0 & 0xFFFFFF)` (unit_0192) |
| `0x9F` | `addr_hi_sz` | Nibble alto de la direccion + tamano (16 bits) | `0x9F000000 \| ((a0>>24 & 0xF)<<16) \| a1`; con `a0=0x88000`, `a1=0x200` → `0x08800000`, 512 B |
| `0xD2` | `reg_d2` | Registro con un valor de la estructura | `0xD2000000 \| a[+36]` (unit_0191) |
| `0xD3` | `mode_d3` | Modo empaquetado: bit 0 fijo y campos en bits 8-10 | `0xD3000001 \| (campos<<8..10)`; en la sublista `0xD3000701` |
| `0xE2` | `color0` | Color RGBA4444 | `0xE2000000 \| (a<<12) \| (b<<8) \| (c<<4) \| (d&15)` (unit_0192) |
| `0xE3` | `color1` | Color RGBA4444 | igual, con otros campos de la estructura |
| `0xE4` | `color2` | Color RGBA4444 | igual |
| `0xE5` | `color3` | Color RGBA4444 | igual |
| `0x12` | `reg_12` | Constante fija del juego | `0x1280011C` identica en boot y oraculo |
| `0x00` | `cmd_00` | Desconocido con carga util | 5,9 % de los comandos, inmediatos `0x40`, `0x80`, `0xC0`… |
| `0x01` | `cmd_01` | Desconocido, bloques con paso `0x40` | `0x100040`, `0x100080`, `0x1000C0`… |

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

## Pendiente

- Semantica de `0x00`/`0x01` (parecen datos de vertices o un bloque de
  transferencia) y de los registros de estado `0x42`, `0x46`, `0x48`, `0x4C`,
  `0x4D`, `0x36`, `0x53`, `0x5B`.
- El `0xD3` del menu (`0xD3000701`) y el `0x10` constante (`0x080000`) definen el
  modo de pantalla: hay que fijarlos antes de dibujar el primer frame.

# Opcodes del GE en PES 6: evidencia medida

Regla confirmada (ver `HALLAZGOS.md`): cada comando es **una palabra**,
`opcode = palabra >> 24`, `inmediato = palabra & 0x00FFFFFF`. Terminadores
`0x0C` (finish) y `0x0D` (end); `0x0F` es `ret`.

Esta tabla solo recoge lo que se ha medido. Donde pone *hipotesis* falta
evidencia directa del codigo del juego antes de implementarlo en el raster.

| Opcode | Estado | Evidencia |
| --- | --- | --- |
| `0x00` | *desconocido* | Aparece 26 veces en la lista del oraculo con inmediatos `0x40`, `0x80`, `0xC0`, `0x100`… alternando con `0x01`. No es NOP puro: el inmediato crece de 0x40 en 0x40 |
| `0x01` | *hipotesis: bloque de datos* | Inmediatos `0x100040`, `0x100080`, `0x1000C0`… (paso 0x40) en el oraculo; `0x1001E0` y `0x9D7964` en nuestra captura |
| `0x04` | *desconocido* | `0x060002` (nuestro) vs `0x060010` (oraculo) |
| `0x08` | **salto a sublista** | El inmediato es la direccion sin byte alto: nuestra `0x9D797C` → `0x089D797C`; oraculo `0x9D7988` → `0x089D7988`, y ahi esta la sublista de 8 palabras |
| `0x0C` | **finish** | Ultima palabra de las cuatro listas |
| `0x0D` | **end** | Terminador con interrupcion (no visto aun en PES 6) |
| `0x0F` | **ret** | Aparece justo antes del finish en listas con sublista |
| `0x10` | *desconocido* | `0x080000` constante en todas las listas: parece un modo/flag |
| `0x12` | *desconocido* | `0x80011C` identico en nuestra captura y el oraculo |
| `0x36` | *desconocido* | `0x001010` (nuestro) vs `0x000000` (oraculo) |
| `0x42` | *desconocido* | `0x437000` vs `0x430000` |
| `0x48`, `0x49` | *hipotesis: float 24 bits* | `0x3F8000` = `0x3F800000 >> 8` = 1.0f; `0x3F0000` = 0.5f |
| `0x9C`–`0x9F` | *hipotesis: vertices* | `0x9E088000` = direccion `0x088000` (base de RAM) y `0x9F000200` = tamano `0x200`; el escritor `0x08985034` emite `0x9E`/`0x9F` en pares |
| `0xD3` | *desconocido* | `0xD3000701`, `0xD3000000` en la sublista del menu |
| `0xE2`–`0xE5` | *hipotesis: texturas* | Aparecen al inicio de la lista de boot (`0xE2 001D0C`, `0xE3 00F3E2`, `0xE4 000C1D`, `0xE5 00E2F3`) |

## Como seguir

1. `PES6_GE_TRACE=64` en el runtime imprime la lista decodificada; con los
   overlays compilados se vera la traza del menu real.
2. `tools/ge_diff_lists.py A.bin B.bin` compara port y oraculo por opcode; los
   opcodes con valor distinto son estado de dibujo, los iguales son constantes.
3. La semantica definitiva de `0x00`/`0x01` y de los registros de vertices hay
   que sacarla del codigo del juego que escribe las listas (escritor en
   `0x08985034` y sus llamantes), no de otra tabla.

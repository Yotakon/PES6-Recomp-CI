# Referencias externas

## PES6ANDROIDPORT (haveniiii, GPL-3.0)

<https://github.com/haveniiii/PES6ANDROIDPORT>. Port de PES 6 PSP (ULES00476) a Android por
recompilación estática, con HLE por syscall. Resuelve los mismos problemas que este proyecto.

**Regla de uso:** solo se leen sus documentos (`docs/`) para entender la lógica y el comportamiento
del juego. No se copia ni se adapta su código (es GPL-3.0; este repo es MIT). Todo lo implementado
aquí se escribe de forma independiente y se verifica contra nuestros propios logs. Se le da crédito
en el README.

### Qué se aprendió (ideas, no código)

| Tema | Su hallazgo | Estado aquí |
|---|---|---|
| `GetVcount` | Debe ser `tiempo / 16683 µs`, no un contador de llamadas a `WaitVblank` (los hilos de sonido también esperan vblank y el juego bajaba a 20 fps) | Hecho (rejilla de vblank en `hle_core.cpp`) |
| Ritmo 30/60 | Frame-end `0x08814980`: espera un vblank y, si la bandera `0x089D7798` está activa y solo pasó uno, espera otro. Menús a 60, partido a 30 | Igual que nuestro análisis |
| Motor a 60 Hz | `match_set_frame_rate` (`0x088E6CAC`) tiene rama de 60 fps; el paso del motor es 1/60·`60/fps`. Sin ella el partido iría al doble | Opcional, no aplicado |
| At3 | El hilo `At3 Sound Thread` (`0x088CADBC`) usa `sceAtrac*` por HLE (decodificación nativa en el host) y `umd0:` como dispositivo de bloques (sectores de 2048 B; `ReadAsync` devuelve 0, el recuento sale de `PollAsync`) | Revisar nuestro `umd0:` y `ReadAsync` |
| Tiempo real | El tiempo del guest sigue al reloj monótono; si todos los hilos esperan, el planificador duerme hasta el siguiente plazo | Equivalente en `play.cpp` |
| Textura por primitiva | Identificar la textura en cada primitiva costaba ~14 % del hilo del juego; la recarga de CLUT (1 M de veces, casi siempre con los mismos bytes) obligaba a rehashear 1 KB | Aplicado: memoria de texturas por ejecución de lista en `ge_raster.cpp` (excluye VRAM) |
| GE en su hilo | El juego espera al GE una vez por cuadro (`sceGeDrawSync`), luego `WaitVblank` + `SetFrameBuf`; con GE asíncrono los FINISH/SIGNAL se encolan y se entregan en el hilo del juego | Pendiente de evaluar |
| Gobernador de CPU | En Android, sin toque en pantalla el sistema baja la frecuencia y el juego pierde fps. Arreglo: `APerformanceHint` con el hilo del juego y del GE, informando el tiempo real de cada cuadro, y espera activa entre cuadros como respaldo | Aplicado: `hint_open`/`hint_frame` y espera activa en `play.cpp` (PES6_HINT=0, PES6_SPIN=0/1); a verificar en `[hint]` y `[fps]` |
| VFPU | `get_src`/`put_dst` genéricos costaban 15-30 % del hilo del juego; especializar `lv.q`, `sv.q`, `vmmul`, `vhtfm` sin prefijo | Pendiente de medir en nuestro AOT |
| Intro PSMF | La intro se salta con un botón; el reproductor se sincroniza con sub-interrupciones de vblank | Revisar |

### Más datos del juego (de sus `docs/03`, `docs/20` §9, `docs/22`; ideas, no código)

- **Pila de escenas:** pares `(estado, contador de frames)` de 8 B desde `0x089ECF88`
  (`[0]` escena principal, `[1]` subestado). Escenas: 0 arranque, 1 comprobación, 2 intro (vídeo),
  3 título, 4 menú, 5 carga/formación, 6 Editar, 7 Liga/ML, 8 partido, 14 entrenamiento, 15 wireless.
  Menú → partido pasa por `4 → 5 → 8`. **Aplicado:** `[seq]` de `play.cpp` leía otra dirección
  (`0x08A0C9A0`, siempre 0); ahora imprime `escena`, `sub` y los dos contadores.
- **Bucle de frame del juego:** `pads_update` → callbacks por frame → tareas de menú → despachador de
  escenas → `display_flip`.
- **Transiciones entre ventanas:** `4 → 5` (carga con `formation.ovl` + `game.ovl` residentes) y `5 → 8`
  son las que hay que medir; buscar en el log el tiempo entre cambios de `escena`.
- **PPSSPP como oráculo:** su cliente WebSocket del depurador remoto de PPSSPP (`memory.read` sobre
  `0x089ECF88`) y un comparador del GE cuadro a cuadro. Idea útil para comparar nuestras transiciones
  y fps con PPSSPP leyendo la misma memoria.
- **GE:** el juego espera al GE una vez por cuadro con `sceGeDrawSync` y luego `WaitVblank` +
  `SetFrameBuf`; nuestro backend Vulkan ya agrupa los dibujos por lote (un `flush` por buffer).

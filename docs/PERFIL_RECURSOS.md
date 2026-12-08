# Perfil de recursos: oráculo vs port

Medido con `tools/perfil_recursos.py` sobre `build/evidencia/partido_ref/ref.log`
(PPSSPPHeadless, 542 s emulados, 1.673.377 líneas, partido completo).

## Qué hace el juego (referencia)

| Recurso | Dato |
| --- | --- |
| Duración / ritmo | 542,1 s emulados, **31 fps** (intérprete; el objetivo real es 60) |
| `sceDisplaySetFrameBuf` | 9.508 llamadas, **stride 512**, formato **1 (5551)** en 9.490; formato 3 (8888) solo 18 (vídeo) |
| Framebuffers en EDRAM | **0x04000000** y **0x04044000** (278.528 B cada uno = 512×272×2), doble buffer; además 0x040CC000 y 0x04154000 en vídeo |
| `sceGeListEnQueue` | **121.109**, **453 listas distintas**, **7,20 por frame** (223/s) |
| Dónde viven las listas | **449 de 453 en EDRAM** (0x04…), solo 4 en RAM |
| Listas fijas por frame | 0x089D78C0, 0x089E3B40 y 0x089D77C0 (9.489 envíos cada una) y 0x040CC000 (9.400) |
| `stall` | siempre 0 |
| Callbacks GE | `cbid=0` en 121.108 de 121.109 |
| Sincronización | `DrawSync` 9.493, `WaitVblankStartCB` 9.914 + `WaitVblankStart` 6.907, semáforos 171k esperas/señales |

## Implicaciones para el port

- **7 listas por frame y todas en EDRAM**: el backend GPU debe leerlas de VRAM
  (no de RAM) y conviene **agrupar los draws y hacer un submit por frame**, no
  uno por lista; si no, 7 esperas de submit a 60 Hz se comen el presupuesto.
- **Doble buffer fijo** 512×272 en 5551: dos imágenes GPU persistentes bastan;
  no hace falta crear imagen por frame.
- **Listas fijas repetidas** (0x089D78C0 y compañía) se reenvían cada frame; si
  su contenido no cambia, se puede cachear la lista de dibujo por hash.
- **Sin callbacks** (`cbid=0`) y **stall=0**: la sincronización puede ser
  simple; `DrawSync` una vez por frame es suficiente.
- El framebuffer 5551 obliga a decidir el render target (RGBA8 + conversión al
  presentar, o `A1R5G5B5_UNORM_PACK16` si el driver lo permite).

## Coste por frame de una lista real (banco sintético)

`tools/ge_bench_list.cpp` coloca la lista real del menú (`0x089D78C0`, volcada
del oráculo) en RAM, aplica su estado y rasteriza N frames:

| Ruta | raster (setup + píxeles) | present |
| --- | --- | --- |
| CPU (16 triángulos, pantalla completa, vértices opacos) | **4,49 ms** | — |
| GPU (mismo listado) | **0,03 ms** | 8,42 ms (lavapipe, software; desglose en la sección siguiente) |

- La lista llena 139k píxeles (512×272) con **16 triángulos**: el coste CPU es
  casi todo píxel.
- Con **7,2 listas/frame** la ruta CPU se va a ~7 × 4,5 = **~32 ms/frame**
  (≈31 fps), que es exactamente el techo observado. La GPU deja el setup en
  ~0,2 ms/frame; el present medido aquí es de **Vulkan por software**
  (lavapipe), no representa a Adreno.
- El present actual espera submit y present (`fence`); en GPU real conviene
  1 submit por frame y sin espera completa para bajar latencia.

## Separar Vulkan de present (`ge_bench_list --no-present`)

`tools/ge_bench_list.cpp` cronometra ya las tres etapas por frame, en ms:

| Etapa | Qué mide |
| --- | --- |
| `raster` | `ge_raster_list`: decodifica la lista y prepara los triángulos en CPU |
| `submit` | `GpuRenderer::flush`: graba el command buffer, `vkQueueSubmit` y espera del fence |
| `present` | `GpuRenderer::present`: blit a la swapchain, `vkQueuePresentKHR` y espera del fence |

`--repeat N` fija los frames (el posicional sigue valiendo) y `--no-present`
(alias `--submit`) ejecuta raster + submit **sin tocar la swapchain**. Lista
real del menú (`build/ge/list_menu.bin`, 16 triángulos, pantalla completa,
`--opaque`, 300 frames, lavapipe):

| Ruta | raster | submit | present | total |
| --- | --- | --- | --- | --- |
| CPU | **5,22** | — | — | 5,22 ms |
| GPU con present | 0,01 | 3,29 | 4,34 | **7,64 ms** |
| GPU `--no-present` | 0,01 | 3,05 | — | **3,07 ms** |

- El desglose confirma que los 8,42 ms de la tabla anterior eran
  **submit + present**: presentar en lavapipe cuesta **~4,3 ms/frame**, más que
  el submit (~3,1 ms), porque `vkCmdBlitImage` + present + fence copian y
  sincronizan toda la imagen cada frame.
- Sin present el bucle baja a 3,07 ms/frame (326 fps): con GPU real (Adreno) el
  presupuesto de 60 Hz lo marca el present, no el raster ni el submit.
- Medido con `taskset -c 4-6 nice -n 19` porque el PPSSPPHeadless de otra
  sesión ocupaba los núcleos 0-3 al ~290 %; con esa carga el mismo banco da
  CPU 18,95 ms, GPU con present 32,84 ms y `--no-present` 12,59 ms (mismos
  órdenes). Repetir con la máquina libre para cifras absolutas.

## Cómo medir el port

- `PES6_PERF=1` imprime `[perf] fps=… raster=… submit=… present=… tex=…` por
  segundo; `tools/bench_ge.sh [SEG] [BIN] [--cpu]` lo resume.
- `tools/emu_prueba.sh` extrae esas líneas del logcat y calcula fps medio/mínimo
  (`FPS_MIN` falla el job si no se alcanza).
- `tools/informe_frames.py LOG` resume cualquier log con `[perf]`, `[ge]`,
  `[tex]` y `[gpu]`: fps medio/mínimo/p50, ms/frame por etapa (media y p50
  aproximado), listas/frame y draws/triángulos por frame. Sin dependencias
  externas; `--json` para encadenarlo con otros scripts.
- `tools/perfil_recursos.py LOG` sirve para cualquier log del oráculo o del
  port: frames, framebuffers, listas y eventos.

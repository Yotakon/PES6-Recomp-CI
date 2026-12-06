# Overlays de PES 6 PSP (`over.afs`)

Subsistema **ovl**. Aquí vive todo lo específico de los módulos de código que el
EBOOT carga desde `PSP_GAME/USRDIR/over.afs`; el ELF principal y su AOT son de
otro subsistema.

Formato del contenedor, medidas y mapa de funciones:
[`docs/HALLAZGOS.md`](../../../docs/HALLAZGOS.md#overlays-overafs-y-formato-mwo3-2026-12-04).

## Contenido

| Ruta | Qué es |
| --- | --- |
| `analysis/pes6_ovl_modules.csv` | 37 módulos: id, carga, texto/datos/bss, tipo y funciones |
| `analysis/pes6_ovl_targets.csv` | 834 destinos `jal` del EBOOT fuera de `.text`, con overlays candidatos |
| `scripts/generar_analisis.sh` | refresca `analysis/ovl/` (mapa y llamadas completas) y copia los resúmenes aquí |
| `scripts/generar_aot.sh` | genera AOT por overlay con `psp_recomp --auto` |
| `generated/` | corpus AOT por overlay y `registro_overlays.*` (**ignorado por git**) |
| `host/overlay_aot.hpp` | declaración que debe usar el cargador al montar un overlay |

El extractor canónico es [`tools/extraer_overlays.py`](../../../tools/extraer_overlays.py).
Los ELF sintéticos quedan en `analysis/ovl/elf/<nombre>.elf` con `.text` en la
dirección de carga y `.data` en `load + text + 0x40`.

## Estado medido

- 36 módulos `MWo3` reales + `area4_dummy` declarado sin payload.
- 23 con código y 13 de datos/heap; los de datos no necesitan AOT.
- Texto 7.060.412 B, datos 1.704.388 B, bss 15.724.928 B.
- 34.980 funciones heurísticas (91,6 % del texto); `game.ovl` es el mayor
  (3,45 MB de texto, 12.011 funciones).
- 834 destinos `jal` del EBOOT fuera de `.text` (454 desde el AOT actual);
  387 tienen función conocida en algún overlay.
- 14.110 llamadas de overlays al texto de otro overlay: el dispatch por
  `(overlay_id, pc)` es obligatorio, no basta la dirección.

## Análisis

```sh
# extrae, genera un ELF por módulo y analiza (2-3 min en el teléfono)
profiles/pes6/overlays/scripts/generar_analisis.sh

# o solo listar / un módulo
tools/extraer_overlays.py --afs assets/pes6_over.afs --listar
tools/extraer_overlays.py --afs assets/pes6_over.afs --solo game.ovl -o analysis/ovl
```

Requiere `assets/pes6_over.afs` y `assets/pes6_EBOOT.ELF`. Nada de bytes del
juego entra en git: `analysis/ovl/{raw,elf}` y `overlays/generated/` están
ignorados.

## AOT por overlay

```sh
# un módulo (recomendado; game.ovl tarda varios minutos solo en analizar)
profiles/pes6/overlays/scripts/generar_aot.sh bootset.ovl

# game.ovl: semillas reducidas (load + destinos del EBOOT) -> ~5 min
SEMILLAS=main profiles/pes6/overlays/scripts/generar_aot.sh game.ovl

# todos los módulos con código (largo)
profiles/pes6/overlays/scripts/generar_aot.sh
```

Estado local: **23/23 módulos de código generados**. `game.ovl` se generó con
`SEMILLAS=main` (540 semillas de entrada → 9.418 funciones, 610.639
instrucciones, 27 unidades); el mapa heurístico completo son 12.011
funciones/772.830 instrucciones, pero exige mucho más tiempo. `psp_recomp` omite
`local_pc`/`entry_id` en unidades sin tabla de entradas; `_renombrar_unidad` los
declara al post-procesar.

`generar_aot.sh` llama a `psp_recomp <elf> --auto <dir> <load> 0x20000
<seeds.txt>` usando como semillas el mapa heurístico del overlay. Después:

1. Renombra los símbolos de cada unidad:
   `recomp_unit_NNNN` → `recomp_unit_ovl_<slug>_NNNN` (el prefijo
   `recomp_unit_` se conserva para que `Runtime` la marque encadenable),
   `register_generated_unit_N` → `ovl_<slug>_reg_N` y
   `register_generated_functions` → `ovl_<slug>_register`.
2. Elimina la llamada a `runtime.register_generated_unit(...)`: el registro
   denso asume una única base/span y con overlays se desactiva; se usa la tabla
   exacta de `register_function`.
3. Genera `generated/registro_overlays.cpp` con
   `bool registrar_overlay_aot(Runtime&, const char* nombre)`.

El **HLE de ficheros** (`profiles/pes6/host/hle_core.cpp`) construye el índice
de `over.afs` al abrirlo: lee el TOC de 36 pares `(bloque, n_bloques)` y las 36
cabeceras `MWo3` (`file_off = bloque * 0x800`). Cuando una lectura de
`sceIoRead`/`sceIoReadAsync` solapa la cabecera de un módulo, llama a
`registrar_overlay_aot` y a `pes6_note_overlay_module`; el log muestra
`[ovl] indice 36 modulos` al abrir y `[ovl] AOT <nombre>` al montar. También
están implementadas las variantes asíncronas (`sceIoOpenAsync`,
`sceIoReadAsync`, `sceIoLseekAsync`, `sceIoWaitAsync`, `sceIoPollAsync`,
`sceIoCloseAsync`), que el EBOOT importa.

Con `PES6_OVL_MOUNT_HOOK=1` se enganchan además los puntos de montaje del gestor
del juego (`0x08879D74` instalador, `0x0887A17C` montaje, `0x0887A040`
descriptor) por pre-dispatch/pre-chained; sirve cuando la lectura no empieza en
la cabecera o llega por DMA. Activa el observador de cadenas y ralentiza, así
que es opcional.

Sin `generated/`, CMake compila `host/overlay_aot_stub.cpp` y
`registrar_overlay_aot` devuelve `false`; así el binario enlaza aunque todavía
no se haya generado el AOT de overlays.

Varios overlays comparten ventana (`0x08D4E800` lo usan `game`, `select`,
`lobby`...). Cada registro sobrescribe las entradas del overlay anterior en esa
ventana. Las llamadas entre módulos salen por
`Runtime::invoke_chained_call`/dispatch por PC, así que solo resuelven si el
otro overlay también está registrado.

## Pendiente

- Compilar y enlazar el corpus completo de los 23 módulos; la generación está
  hecha, pero son ~186 MB de C++ y en el teléfono conviene hacerlo por módulos.
- Verificar en ejecución real del juego que el primer `sceIoRead` de `over.afs`
  cae en la cabecera `MWo3`: el hook ya se probó con el `over.afs` real
  (`0x8000` → `bootset`, sync y async) y con el registro generado.
- Cobertura de funciones: 91,6 % heurística; `game.ovl` quedó en 610.639
  instrucciones con semillas reducidas (79 % del mapa heurístico).

## Verificación del corpus AOT (CI)

`generar_aot.sh` ya no se conforma con generar "lo que pueda": cuenta los
módulos con código del `.afs` (23 de los 36 presentes; los otros 13 son
datos/heap y `area4_dummy` no tiene payload), exige que **todos** queden
generados y escribe `generated/registro_overlays.json` como manifiesto:

- `modulos_codigo`, `generados`, `unidades`, `faltantes` y `fallos` (con motivo).
- Política de semillas por módulo (`semillas_main_overlays`) y segundos de cada
  uno, para ver dónde se va el tiempo.

Si falta un módulo, aborta salvo `OVL_PERMITIR_FALTANTES=1` (solo depuración).
`scripts/verificar_aot.py` es la comprobación independiente que usa el workflow:

```sh
# manifiesto esperado derivado del .afs, sin fiarse del corpus
tools/extraer_overlays.py --afs assets/pes6_over.afs \
  --manifiesto-esperado /tmp/esperado.json
# corpus y binario arm64
profiles/pes6/overlays/scripts/verificar_aot.py \
  --esperado /tmp/esperado.json \
  --generado profiles/pes6/overlays/generated/registro_overlays.json \
  --dir profiles/pes6/overlays/generated --binario build/pes6/pes6_native \
  --minimo 23
```

Comprueba conjunto esperado = generado, `faltantes` vacío, que cada carpeta
tenga unidades y `generated_registry.cpp`, que `registro_overlays.cpp` tenga una
rama por módulo y que el binario contenga el símbolo `ovl_<slug>_register` de
cada uno (si CMake no ve el corpus cae al stub y aquí falla).

### Cache de CI

La clave de `actions/cache` de `build-corpus.yml` es
`overlays-aot-v2-<tag>-<sha256 del over.afs>-<overlays_version>-<hash de
extraer_overlays.py, generar_aot.sh, verificar_aot.py y codegen_main.cpp>`.
Antes solo incluía el tag: reemplazar el asset `pes6_over.afs` no invalidaba
nada. Para forzar regeneración sin tocar el asset:

```sh
gh workflow run build-corpus.yml -f tag=corpus -f source=elf \
  -f overlays_version=$(date +%s)
```

Si la generación completa se pasa de tiempo, `OVL_SEMILLAS_MAIN="game.ovl"`
reduce las semillas solo de ese módulo (`SEMILLAS=main` lo hace con todos);
por defecto va vacío para mantener la cobertura total. El paso imprime
`[ovl] N modulos AOT` y su duración, y el workflow sube el manifiesto como
artefacto `overlays-manifiesto`.

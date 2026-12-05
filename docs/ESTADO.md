# Estado y auditoria (2026-12-04)

Auditoria de la cadena completa sobre el ELF local (`ULES00476`, SHA-256
`c3975f60...19d9ab`). El repositorio no incluye el ELF ni el corpus generado.

## Veredicto

| Fase | Estado | Detalle |
| --- | --- | --- |
| 0. Herramientas | Hecha | Descifrado, ELF, overlays e imports |
| 1. Cargador | Hecha | Imagen de 21 MB en direcciones reales |
| 2. AOT del ELF principal | En curso | 4.421 funciones; 233 candidatos verificados; faltan 870 solo-prólogo y overlays |
| 3. Runtime/HLE | En curso | 229 stubs + 31 handlers reales de arranque; sin verificar |
| 4. GE | Sin empezar | Sin renderer |
| 5. Audio | Sin empezar | Sin SAS/ATRAC3+ |
| 6. Video | Sin empezar | Sin sceMpeg |
| 7. Host Android | Sin empezar | Solo bootstrap de consola |

El proyecto esta mas cerca de "analisis + cargador + generador" que de un port
ejecutable: falta toda la capa de plataforma y los overlays.

## Fallos que bloqueaban la fase 2 (corregidos)

### 1. `psp_recomp` leia instrucciones como bytes

`psp_recomp <ELF> <csv> <salida>` espera tres columnas posicionales:

```
nombre, direccion, tamano_en_bytes(hex)
```

El CSV de `psp_analyze` trae `name,address,instructions,...`. Al pasarlo tal
cual, `"60"` se interpretaba como `0x60` = 96 B (24 instrucciones) en vez de
60 instrucciones (240 B). Resultado medido antes del arreglo:

- 4.219 de 4.470 funciones truncadas.
- 139.807 de 261.845 instrucciones generadas (53,4 %).
- `sub_08804000` terminaba en `0x0880405C` en vez de `0x088040EC`.
- `sub_0898EC08` terminaba en el `mfc1` y saltaba a `0x0898EC0C` sin registrar.

Arreglo: `tools/preparar_csv_aot.py` convierte el CSV a `name,address,size`
(`instructions * 4`, que incluye los delay slots) antes de invocar el generador.
`generar_aot.sh` lo llama siempre.

### 2. Registro duplicado en cada unidad

`psp_recomp` en modo manual escribe en **cada** unidad:

- una copia de los 229 wrappers `static void import_N(...)`;
- una definicion de `void register_generated_functions(Runtime&)`.

Junto al `generated_registry.cpp` propio, el enlace falla con 15 definiciones
del mismo simbolo:

```
duplicate symbol: psprecomp::register_generated_functions(psprecomp::Runtime&)
```

Arreglo: `tools/limpiar_unidad_aot.py` elimina de cada `part_NNNN.cpp` esos dos
bloques (con conteo de llaves que respeta cadenas y comentarios). El registro
unico lo sigue generando `tools/registro_aot.py`.

### 3. Limite de `.text` incorrecto

`.text` termina en `0x08998A0C`, no en `0x08998B9C`. El limite anterior incluia
los primeros 50 stubs de import (`jr $ra` de 8 B) como si fueran funciones.
`filtrar_funciones.py` usa ahora el final real. Eso baja el corpus de 4.470 a
**4.420 funciones** y evita registrar stubs que ya cubre la tabla de imports.

## Verificacion de la cadena (2026-12-04)

- `pes6_native` enlaza y arranca: **4.650 funciones registradas** con el corpus
  base (4.421 AOT + 229 wrappers). Con los 233 candidatos verificados se generó
  un corpus de 4.654 funciones / 274.616 instrucciones / 16 lotes / 42 MB; el
  build de ese corpus queda pendiente de verificar.
- `--run` y `--trace` son el punto de entrada actual; el perfil ya registra los
  229 stubs HLE y 31 handlers reales de arranque (memoria, tiempo, hilos, ctrl,
  display y ficheros). El arranque completo sigue sin verificar.
- El corpus ya no se trunca: `sub_08804000` cubre sus 60 instrucciones
  (`0x08804000`-`0x088040EC`) y `sub_0898EC08` ejecuta su `jr $ra`.

## Cobertura real del ELF principal

| Metrica | Valor |
| --- | --- |
| `.text` | `0x08804000`-`0x08998A0C`, 1.657.356 B (414.339 instrucciones) |
| Funciones AOT | 4.421 base; 4.654 con los 233 verificados |
| Instrucciones AOT | 261.803 base; 274.616 con verificados |
| Bytes cubiertos (union) | 1.029.364 de 1.657.356 (62,1 %) |
| C++ generado | 15 lotes / 40 MB base; 16 lotes / 42 MB con verificados |
| Prologos `addiu sp,sp,-N` | 3.930: 2.821 cubiertos, **1.109 en huecos** |
| Destinos `jal` unicos | 3.378: 2.812 AOT, 130 stubs de import, **435 en overlays** |

Los 1.109 prólogos de los huecos **no son todos funciones de tabla de salto**.
`tools/tablas_salto.py` los cruza con tablas, punteros y constantes:

| Evidencia | Candidatos |
| --- | --- |
| Puntero absoluto en `.data` | 214 |
| Tabla de salto + puntero en `.data` | 22 |
| `lui`+`ori/addiu` inmediato | 3 |
| Solo prólogo (sin referencia estática) | **870** |

Hay 180 tablas de salto detectadas (1.769 destinos absolutos), pero casi todos
sus destinos son bloques internos de funciones ya cubiertas: solo 22 coinciden
con un prólogo de hueco y esos 22 también tienen puntero en datos. Los 233
candidatos con referencia estática y sin instrucciones no soportadas están en
`pes6_prologos_verificados.csv`; los 1.109 completos, en
`pes6_prologos_hueco.csv`. Los 870 sin referencia son candidatos (código muerto
o punteros cargados desde los AFS en tiempo de ejecución); no se añaden por
defecto. Los 435 destinos de `jal` fuera
del ELF principal se reparten asi:

| Ventana | Llamadas | Overlays que comparten ventana |
| --- | --- | --- |
| `0x08D4E800` | 332 | `game.ovl`, `league_common`, `select`, `defaultdataset`, `lobby` |
| `0x08CD5800` | 49 | `select1`, `formation` |
| `0x08C16000` | 34 | `leagueWork`, `netlib`, training_* |
| `0x08D17800` | 14 | `enter`, `title`, `bootset`, `result`, `ending`, `training_free`, `mc_conv` |
| `0x08AA6000` | 3 | `memorycard`, `gameanime2_dummy` |
| `0x090CB800` | 3 | `training_common`, `realcondition*` |

`game.ovl` es imprescindible incluso para el bucle principal, no solo para el
menú. Sin AOT de overlays el binario se detiene en la primera llamada.

## Estado del bootstrap

- `pes6_native <ELF>` carga, registra y cuenta; `--run N` / `--trace N` ejecutan.
- El contexto inicial se fija con un hook de pre-despacho: `$gp` del módulo,
  `$sp=0x09F00000`, `$ra=0`. El entry `0x089943DC` ya no falla en la primera
  escritura.
- El perfil registra **229 stubs HLE** generados (`hle_stubs.cpp`) y **31
  handlers reales** de arranque (`hle_core.cpp`: SysMem, ThreadMan, IoFileMgr,
  sceCtrl, sceDisplay, tiempo y ficheros), además de 26.435 trampolines de
  reanudación (`resume_stubs.cpp`). El arranque completo sigue sin verificar.
- `config/pes6_ules00476.toml` y `config/pes6/title.toml` son declarativos: ningun
  script los lee. Las rutas y direcciones estan duplicadas en los scripts.

## Imports

- 229 NID en 28 modulos. Concentracion: ThreadMan 31, sceMpeg 24, sceSasCore 21,
  sceUtility 17, IoFileMgr 17, sceGe_user 11, sceAtrac3plus 10, sceAudio 9.
- `configs/nids.csv` del framework solo tiene 42 entradas (las que usa VCS):
  **175 de los 229 NID de PES 6 quedan sin nombre**. Para implementar HLE hay que
  completar el mapa (pspsdk o base de NID) o trabajar por modulo+NID.
- El perfil importa el HLE de `ThreadManForUser`, `IoFileMgrForUser`,
  `SysMemUserForUser`, `ModuleMgrForUser`, `LoadExecForUser`, `UtilsForUser`,
  `sceCtrl`, `sceDisplay` y `sceGe_user` antes de poder dibujar nada.

## Overlays

- 37 modulos con ventanas de carga declaradas en el ELF (hasta 11 MB para
  `dlheaparea.ovl`); varios comparten direccion y nunca coexisten.
- No se han extraido del `0_text.afs` ni analizado: no hay mapa de funciones,
  ni AOT, ni dispatcher por modulo.
- El `psp_0_text.afs` local (673.185.792 B) no empieza por `AFS\0` ni contiene
  `~PSP`/ELF; el contenedor no esta identificado (tabla de registros de 16 B al
  principio). Antes de extraer overlays hay que resolver ese formato o partir
  de la ISO.
- El loader actual solo monta segmentos del ELF; el runtime no sabe cargar un
  PRX de overlay ni reubicarlo.
- Hace falta un dispatch `(overlay_id, direccion)` porque la direccion sola es
  ambigua. No vale un unico mapa global.

## Riesgos y decisiones abiertas

1. **HLE**: ya existen 229 stubs y 31 handlers reales de arranque. El coste
   restante es GE, audio y vídeo; el perfil VCS del framework tiene 226 registros
   HLE (MIT), pero la política del repo dice no reutilizar perfiles de otros
   juegos. Decisión: mover el HLE genérico de plataforma a `src/hle` del
   framework (o a un módulo compartido) en vez de duplicarlo por perfil.
2. **Prólogos sin referencia**: 870 candidatos no tienen tabla ni puntero
   estático. Hay que decidir si son código muerto o se cargan desde los AFS; no
   conviene añadirlos a ciegas. Los 233 verificados ya están identificados.
3. **VFPU**: resuelto. El decoder mapea ya el grupo VFPU4 g1 op 28-31
   (`vi2uc/vi2c/vi2us/vi2s`, con `vi2uc.q` en `0x08990164`) y el runtime
   reproduce el truncado de bits de PPSSPP; `sub_08990150` entra en el corpus.
   Tambien se baja `break` (`0x000001CD`) como no-op de depuracion: eran las 24
   unicas instrucciones no soportadas que quedaban en `.text`.
4. **Memoria**: el juego reserva 21 MB de los 32 MB; el .bss del host y los
   buffers de GE/audio no pueden crecer sin cuidado.
5. **Legal/reproducibilidad**: el corpus generado está ignorado por git, así que
   CI no lo compila y nadie detecta roturas como las dos anteriores. Opciones:
   corpus en repo privado, o CI con el ELF del usuario y un test sintético.
6. **Pin de pspdecrypt**: `descifrar_eboot.sh` clona `HEAD`; el SHA del ELF solo
   se reproduce si se fija el commit de la herramienta.

## Plan recomendado

1. **Cerrar fase 2**: compilar/verificar el corpus con los 233 candidatos
   verificados (el CSV merge ya se genera con `--merge`), decidir si los 870
   solo-prólogo son código muerto o se cargan desde los AFS y revisar los
   overlays. Los lowers VFPU y `break` ya están cubiertos por tests sintéticos.
2. **Arranque**: verificar `--run`/`--trace` con el hook de contexto y el HLE de
   arranque; localizar la primera función/overlay que falte.
3. **HLE de arranque**: completar ThreadMan, IoFileMgr, SysMem, ModuleMgr,
   LoadExec, Utils, sceCtrl y sceDisplay; después stubs de GE para el primer frame.
4. **Overlays**: extraer cada PRX del `0_text.afs`, analizarlo y generar AOT por
   módulo; añadir el dispatcher por `(overlay_id, pc)` y el cargador PRX.
5. **GE**: display lists a Vulkan/GLES; texturas, blending y formatos de vértice.
6. **Audio/vídeo/input**: sceSasCore + ATRAC3+, sceMpeg, mandos/touch.
7. **Host Android**: SDL3, APK de debug y lectura de la ISO del usuario.

## Reproducir

```sh
# 1. framework
cmake -S third_party/PSPRecomp -B build/psprecomp -G Ninja -DPSPRECOMP_PROFILE=""
ninja -C build/psprecomp psp_analyze psp_recomp

# 2. analisis y filtro (.text real: 0x08804000-0x08998A0C)
build/psprecomp/psp_analyze assets/pes6_EBOOT.ELF build/pes6/analysis/report.json
python3 tools/filtrar_funciones.py profiles/pes6/analysis/pes6_functions.csv \
        profiles/pes6/analysis/pes6_functions_aot.csv 0x08804000 0x08998A0C

# 3. corpus (convierte instructions->size y limpia el registro duplicado)
profiles/pes6/scripts/generar_aot.sh

# 4. binario
cmake -S . -B build/all -G Ninja -DCMAKE_BUILD_TYPE=Release
ninja -C build/all -j2 pes6_native
build/all/pes6/pes6_native assets/pes6_EBOOT.ELF
```

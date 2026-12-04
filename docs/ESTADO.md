# Estado y auditoria (2026-12-04)

Auditoria de la cadena completa sobre el ELF local (`ULES00476`, SHA-256
`c3975f60...19d9ab`). El repositorio no incluye el ELF ni el corpus generado.

## Veredicto

| Fase | Estado | Detalle |
| --- | --- | --- |
| 0. Herramientas | Hecha | Descifrado, ELF, overlays e imports |
| 1. Cargador | Hecha | Imagen de 21 MB en direcciones reales |
| 2. AOT del ELF principal | En curso | 4.420 funciones; faltan tablas de salto, overlays y 1 funcion VFPU |
| 3. Runtime/HLE | Sin empezar | 0 de 229 imports implementados |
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

- `pes6_native` enlaza y arranca: 35,9 MB, **4.649 funciones registradas**
  (4.420 AOT + 229 wrappers de import).
- `--entry` ejecuta el entry con `sp`/`gp` y llega hasta la primera import:
  `SysMemUserForUser::sceKernelSetCompiledSdkVersion` (stub `0x08998B1C`).
- `--run` sin contexto sigue fallando en la primera escritura
  (`sp=0xFFFFFFF0`): el dispatcher no da contexto inicial; `--entry` lo simula
  con un trampolin.
- El corpus ya no se trunca: `sub_08804000` cubre sus 60 instrucciones
  (`0x08804000`-`0x088040EC`) y `sub_0898EC08` ejecuta su `jr $ra`.

## Cobertura real del ELF principal

| Metrica | Valor |
| --- | --- |
| `.text` | `0x08804000`-`0x08998A0C`, 1.657.356 B (414.339 instrucciones) |
| Funciones AOT | 4.420 |
| Instrucciones AOT | 261.795 (63,2 %) |
| Bytes cubiertos (union) | 1.029.328 de 1.657.356 (62,1 %) |
| C++ generado | 15 lotes, 40 MB |
| Prologos `addiu sp,sp,-N` | 3.930: 2.821 cubiertos, **1.109 en huecos** |
| Destinos `jal` unicos | 3.378: 2.812 AOT, 130 stubs de import, **435 en overlays**, 1 en VFPU |

Los 1.109 prologos de los huecos son funciones alcanzadas solo por tabla de
salto o registro; no las siembra `psp_analyze`. Los 435 destinos de `jal` fuera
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

- `pes6_native <ELF>` carga, registra y cuenta; no ejecuta.
- `--run` no funciona todavia: `Runtime::run()` solo fija `pc`. El entry
  `0x089943DC` empieza con `addiu sp,sp,-0x10` y con `sp=0` la primera escritura
  cae fuera de RAM. Falta dar contexto inicial (sp, a0/a1, ra) y scheduler.
- `--entry [--sp HEX]` ejecuta el entry con un trampolin que fija `sp`, el `gp`
  del modulo y `a0/a1=0`; se detiene en la primera import
  (`SysMemUserForUser::sceKernelSetCompiledSdkVersion`, `0x08998B1C`).
- No hay ningun `register_hle` en el perfil: la primera import detiene la
  ejecucion con `Missing HLE import ...`.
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

1. **HLE**: escribir 229 funciones desde cero es el mayor coste. El perfil VCS
   del framework ya tiene 226 registros HLE (kernel, GE, audio) bajo licencia
   MIT, pero la politica del repo dice no reutilizar perfiles de otros juegos.
   Decision: mover el HLE generico de plataforma a `src/hle` del framework (o a
   un modulo compartido) en vez de duplicarlo por perfil.
2. **Tablas de salto**: sin sembrar los 1.109 prologos, cualquier `switch`
   compilado puede saltar a una direccion no registrada. Es el siguiente
   bloqueo tecnico de la fase 2, antes del HLE.
3. **VFPU**: `sub_08990150` usa `vi2uc.q` (`0xD03C8080`) en `0x08990164`; el
   decoder no mapea el grupo VFPU4 g1 op 28-31. La funcion la llaman rutinas de
   `0x08812xxx`, asi que bloquea el arranque, no solo un efecto visual. Hay que
   anadir `vi2uc/vi2c/vi2us/vi2s`, y revisar los overlays.
4. **Memoria**: el juego reserva 21 MB de los 32 MB; el .bss del host y los
   buffers de GE/audio no pueden crecer sin cuidado.
5. **Legal/reproducibilidad**: el corpus generado esta ignorado por git, asi que
   CI no lo compila y nadie detecta roturas como las dos anteriores. Opciones:
   corpus en repo privado, o CI con el ELF del usuario y un test sintetico.
6. **Pin de pspdecrypt**: `descifrar_eboot.sh` clona `HEAD`; el SHA del ELF solo
   se reproduce si se fija el commit de la herramienta.

## Plan recomendado

1. **Cerrar fase 2**: sembrar tablas de salto (los 1.109 prologos), completar el
   lowers VFPU de `0x08990150`, verificar que el 100 % de `.text` tiene funcion
   registrada y anadir un test AOT sintetico a CI.
2. **Contexto inicial**: exponer en el framework un `run` con contexto (sp,
   a0/a1, ra) o un `entry_context`; probar el entry hasta la primera import.
3. **HLE de arranque**: ThreadMan, IoFileMgr, SysMem, ModuleMgr, LoadExec,
   Utils, sceCtrl y sceDisplay; despues stubs de GE para llegar al primer frame.
4. **Overlays**: extraer cada PRX del `0_text.afs`, analizarlo y generar AOT por
   modulo; anadir el dispatcher por `(overlay_id, pc)` y el cargador PRX.
5. **GE**: display lists a Vulkan/GLES; texturas, blending y formatos de vertice.
6. **Audio/video/input**: sceSasCore + ATRAC3+, sceMpeg, mandos/touch.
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

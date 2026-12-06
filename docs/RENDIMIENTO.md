# Perfilado y fast-paths nativos

Metodologia para decidir que funciones del guest merecen un fast-path nativo.
El perfilado mide **despachos**, no tiempo: sirve para ordenar candidatos y
luego se valida con una medida de CPU. No se debe optimizar por intuicion ni
por el nombre de la funcion.

## Requisitos y linea base

- Compilar sin `PSPRECOMP_AOT_PRODUCTION_FASTPATHS` (opcion por defecto en
  `OFF`). Con esa macro los contadores y el bucle de diagnostico se compilan
  fuera y las variables de entorno de esta pagina no producen perfil.
- Usar el mismo binario, corpus, assets y semilla de entrada en todas las
  medidas. Anotar commit, SHA-256 del ELF y de los AFS.
- Release, `taskset -c 0-3 nice -n 19`, sin compilaciones ni pruebas en
  paralelo. En el telefono, anotar modelo, gobernador y temperatura; una medida
  con el telefono caliente no es comparable.
- No mezclar `PESPRECOMP_PROFILE_DISPATCH` con `PES6_TRACE`,
  `PSPRECOMP_TRACE_ON_ERROR`, `PES6_GE_TRACE` ni `PESPRECOMP_TRACE_PC`: esos
  modos cambian el camino de despacho y el perfil deja de representar la
  ejecucion normal.
- La linea base de velocidad se toma **sin** las variables de perfil, tres
  ejecuciones, y se normaliza por los despachos ejecutados. El scheduler duerme
  hasta el proximo vblank o delay, asi que el tiempo de pared incluye esperas:
  usar tiempo de CPU (`time -p`: `user + sys`) y, si esta disponible,
  `perf stat -e cycles,instructions`, no solo `real`.

## 1. Perfil de despachos

```sh
mkdir -p build/perfil
PSPRECOMP_PROFILE_DISPATCH=1 \
  taskset -c 0-3 nice -n 19 \
  build/all/pes6/pes6_native assets/pes6_EBOOT.ELF --run 200000000 \
  > build/perfil/run.out 2> build/perfil/profile.log
```

Salida relevante:

```text
[profile] dispatch limit pc=0x08XXXXXX unique=NNNN
[profile] 0x08XXXXXX count=NNNNNNN name=sub_08XXXXXX
...
```

- `dispatch limit`: el bloque se imprime cuando una llamada a `run()` agota su
  presupuesto. No se imprime si el hilo se bloquea o el runtime para antes.
- `unique`: funciones distintas vistas en ese bloque.
- `count`: numero de **entradas de despacho** a esa PC. No son instrucciones
  ni ciclos. Una funcion que se ejecuta por chaining dentro de otra unidad no
  suma en `[profile]`; para eso esta `PSPRECOMP_COUNT_PC`.
- Hasta 20 filas por bloque, ordenadas de mayor a menor. Las filas con
  `name=unknown` no estan en el mapa de funciones (overlay sin registrar,
  destino de tabla o direccion fuera del corpus).

### El scheduler trocea la ejecucion

`profiles/pes6/host/main.cpp` llama a `runtime.run()` en trozos de como maximo
**50.000 despachos** por hilo y turno. Cada trozo que llega al limite imprime su
propio bloque `[profile]`, con su propio `unique` y su propio top 20. Un
`--run 200000000` no produce un unico perfil global: produce muchos bloques.

Consecuencias:

1. Para ordenar, hay que **sumar por PC** todos los bloques del log, no leer
   solo el primero ni el ultimo.
2. La suma es una **cota inferior**: una PC que no entra en el top 20 de un
   bloque no aporta su count en ese bloque. Sirve para detectar los muy
   calientes, no para un ranking exacto del puesto 21 al 50.
3. `PSPRECOMP_PROFILE_DISPATCH_START` y `..._COUNT` son **relativos a cada
   llamada a `run()`**, no al total del proceso. No sirven para saltarse el
   arranque completo; solo para mirar una ventana dentro de cada trozo de
   50.000. Para un offset global haria falta cambiar el host/runtime (mejora
   pendiente, no asumir que existe).

Suma aproximada de los bloques:

```sh
awk '/^\[profile\] 0x/ {
       pc=$2; c=$3; sub(/^count=/, "", c);
       nombre=$4; sub(/^name=/, "", nombre);
       suma[pc]+=c; bloques[pc]++; nombres[pc]=nombre
     }
     END {
       for (p in suma)
         printf "%s %d %d %s\n", p, suma[p], bloques[p], nombres[p]
     }' build/perfil/profile.log \
  | sort -k2,2nr > build/perfil/agregado.txt
head -50 build/perfil/agregado.txt
```

`bloques` indica en cuantos trozos aparecio la PC. Una funcion caliente de
verdad aparece en muchos bloques; una que solo sale al arrancar aparece en uno
o dos.

### Perfil de una ventana

Para estudiar una fase concreta dentro de un trozo:

```sh
PSPRECOMP_PROFILE_DISPATCH=1 \
PSPRECOMP_PROFILE_DISPATCH_START=10000 \
PSPRECOMP_PROFILE_DISPATCH_COUNT=40000 \
  build/all/pes6/pes6_native assets/pes6_EBOOT.ELF --run 200000000 \
  > build/perfil/ventana.out 2> build/perfil/ventana.log
```

Salida:

```text
[profile-window] start=10000 executed=50000 sampled=40000 pc=0x08XXXXXX unique=NNNN
[profile-window] 0x08XXXXXX count=NNNNNNN name=sub_08XXXXXX
```

Imprime hasta 30 filas. `executed` es el despacho en el que termino el trozo,
`sampled` lo que se conto desde `start`. La ventana se repite en cada trozo de
50.000, asi que sigue siendo una muestra por turno, no una ventana global.

## 2. Contar PCs concretas

`PSPRECOMP_COUNT_PC` acepta hasta **ocho** direcciones separadas por comas y
cuenta tanto el despacho exterior como `invoke_chained_call`. Es la forma barata
de responder "¿esta rutina se ejecuta?" sin perturbar la partida como el tracer.

```sh
PSPRECOMP_COUNT_PC=0x08804000,0x088C4330,0x088D9490 \
  build/all/pes6/pes6_native assets/pes6_EBOOT.ELF --run 20000000 \
  > build/perfil/count.out 2> build/perfil/count.log

grep '^\[count-pc\]' build/perfil/count.log
```

```text
[count-pc] pc=0x08804000 hits=NNNNNNN
```

- Los contadores son globales al proceso y se imprimen al salir
  (`report_counted_pcs()`), no por trozo.
- `hits` no distingue hilos ni momentos; para eso se combina con
  `PSPRECOMP_PROFILE_DISPATCH` en una ejecucion aparte.
- Coste bajo, pero no nulo: no se usa durante la medida final de velocidad.

## 3. Contar despachos y chaining

```sh
PSPRECOMP_REPORT_DISPATCH_COUNT=1 \
  build/all/pes6/pes6_native assets/pes6_EBOOT.ELF --run 20000000 \
  > build/perfil/dispatch.out 2> build/perfil/dispatch.log
```

```text
[dispatch-count] executed=NNNNNNN chained=NNNNNNN total=NNNNNNN pc=0x08XXXXXX
```

Sirve para normalizar la medida: dos ejecuciones solo son comparables si
`total` y la fase son equivalentes. `chained` es la parte que no aparece en
`[profile]`.

## 4. Como leer la salida

| Campo | Significado | Uso |
| --- | --- | --- |
| `dispatch limit pc=` | PC en la que se agoto el trozo | Comprobar que el trozo llego al limite y no paro por bloqueo |
| `unique=` | PCs distintas del bloque | Detectar si el perfil se dispersa o se concentra |
| `count=` | Entradas de despacho a esa PC en el bloque | Ordenar candidatos |
| `name=` | Nombre del mapa de funciones | Si es `unknown`, resolver overlay/mapa antes de proponer nada |
| `[profile-window] sampled=` | Despachos contados en la ventana | Saber el denominador del porcentaje |
| `[count-pc] hits=` | Entradas a una PC concreta, incluido chaining | Confirmar hipotesis antes de tocar el generador |
| `[dispatch-count] chained=` | Llamadas resueltas por chaining | Explicar diferencias entre perfil y conteo real |

Porcentaje de una PC en una fase:

```text
% = suma_de_count_de_la_PC / despachos_de_la_fase * 100
```

`despachos_de_la_fase` no es la suma de las 20 filas impresas: esas filas
omiten la cola. Se toma de `[dispatch-count] total` por bloque (ejecucion
aparte con la misma fase) o, si se usa la ventana, de su `sampled=`. Los
bloques completos son de 50.000 despachos; el ultimo puede ser parcial y los
bloques que terminan por bloqueo no imprimen perfil.

No se compara el porcentaje de arranque con el de un partido, ni el de un
binario con corpus distinto. Tampoco se comparan counts entre builds con
`PSPRECOMP_AOT_PRODUCTION_FASTPATHS` distinto.

En ventanas de overlay compartidas una misma PC puede ser codigo de modulos
distintos y el perfil no incluye `overlay_id`. Antes de proponer un fast-path
en esas direcciones hay que cruzar el count con el modulo activo
(`[ovl]`/registro de ModuleMgr) o confirmarlo con una ejecucion por overlay.

## 5. Que se considera caliente

Un candidato se marca caliente si cumple **todas**:

1. Aporta **>= 1 %** de los despachos de la fase, o esta en el top 50 agregado
   cuando la fase es lo bastante larga.
2. Aparece en **>= 50 %** de los bloques de esa fase (no es un pico de
   arranque ni una cinematica).
3. Su `count` agregado es **>= 1.000.000** de entradas, para que el ahorro sea
   medible por encima del ruido.
4. La ruta es del guest, no un wrapper HLE, un import, un trampolin de resume
   ni una hoja `jr $ra` ya registrada por `pes6_register_leaf_returns`.

No se considera caliente una funcion que solo sale en el primer bloque, una
que se ejecuta una vez por frame con coste alto (mejor mirar el lowering) ni
una que aparece como `unknown` sin mapa resuelto.

## 6. Cuando proponer un fast-path nativo

Un fast-path sustituye una funcion del guest por C++ nativo. Solo compensa si
el coste dominante es el **despacho** y la funcion es pequena; si el cuerpo
tiene cientos de instrucciones, el ahorro relativo es menor y el riesgo de
divergencia es mayor. Criterios:

- Hoja o casi hoja: no llama a imports, no hace syscalls, no bloquea, no usa
  el scheduler, no depende del hilo actual salvo por registros.
- Control de flujo simple: sin `jalr` a tabla no resuelta, sin `break`, sin
  saltos a direcciones calculadas en tiempo de ejecucion.
- Efectos limitados a registros y a memoria dentro de un rango conocido;
  nada de efectos laterales en VRAM/GE, ficheros, semaforos o audio.
- ABI verificada leyendo el AOT y el contexto: que registros lee, que escribe,
  donde deja `pc`/`v0` al volver y si usa delay slots de forma relevante.
- Semantica reproducible: se puede comparar contra el AOT con los mismos
  registros y memoria de entrada.

Flujo de trabajo:

1. Medir la fase con `PSPRECOMP_PROFILE_DISPATCH` y sumar por PC.
2. Confirmar con `PSPRECOMP_COUNT_PC` que la rutina se ejecuta tambien por
   chaining y en el momento esperado.
3. Leer la funcion AOT (`profiles/pes6/generated/`) y escribir su contrato:
   entradas, salidas, memoria tocada, casos limites.
4. Implementar en `profiles/pes6/host/` (por ejemplo
   `pes6_native_fast_paths.cpp`) una funcion
   `void fast_xxx(Runtime &, AllegrexContext &)` que lea `ctx.gpr[]`, escriba
   el resultado y deje `ctx.pc` como lo dejaria el guest. Nada de bloqueos ni
   de llamadas al scheduler.
5. Registrar con
   `runtime.register_native_fast_path(0x08XXXXXX, fast_xxx);` en el bootstrap
   del perfil, no en `psprecomp_core`.
6. Hacer que el generador emita `rt.invoke_native_fast_path(0x08XXXXXX, ctx);`
   al entrar en esa funcion, como hace el perfil VCS. **Sin esa llamada el
   registro queda inerte** y el AOT sigue ejecutandose. Esto obliga a regenerar
   el corpus de esa unidad.
7. Anadir una prueba de equivalencia AOT vs nativo con estados de entrada
   (incluidos ceros, negativos y saturacion) y comparar registros y memoria.
8. Medir de nuevo: misma fase, mismo `dispatch-count`, tres ejecuciones, tiempo
   de CPU. Se acepta si la mejora supera el ruido y no cambia el
   comportamiento observable (frames, audio, guardado).

El fast-path vive en el perfil y contiene la direccion del juego; el runtime
reutilizable no debe conocer direcciones de PES 6. Si la funcion no es segura,
se deja el AOT y se documenta por que.

## 7. Los 50 PC mas calientes

Tabla para rellenar tras las ejecuciones. `despachos` es la suma de `count`
de todos los bloques de la fase; `%` usa el total muestreado de esa fase;
`bloques` es en cuantos bloques aparecio. No se inventan valores ni se
extrapolan las filas 21-50: si el top 20/30 truncado no las da, se anota
`pendiente` y se mejora la captura (subir el limite de filas o agregar en el
host) antes de decidir.

| # | PC | Funcion | Despachos | % fase | Bloques | Notas |
| --- | --- | --- | --- | --- | --- | --- |
| 1 | | | | | | |
| 2 | | | | | | |
| 3 | | | | | | |
| 4 | | | | | | |
| 5 | | | | | | |
| 6 | | | | | | |
| 7 | | | | | | |
| 8 | | | | | | |
| 9 | | | | | | |
| 10 | | | | | | |
| 11 | | | | | | |
| 12 | | | | | | |
| 13 | | | | | | |
| 14 | | | | | | |
| 15 | | | | | | |
| 16 | | | | | | |
| 17 | | | | | | |
| 18 | | | | | | |
| 19 | | | | | | |
| 20 | | | | | | |
| 21 | | | | | | |
| 22 | | | | | | |
| 23 | | | | | | |
| 24 | | | | | | |
| 25 | | | | | | |
| 26 | | | | | | |
| 27 | | | | | | |
| 28 | | | | | | |
| 29 | | | | | | |
| 30 | | | | | | |
| 31 | | | | | | |
| 32 | | | | | | |
| 33 | | | | | | |
| 34 | | | | | | |
| 35 | | | | | | |
| 36 | | | | | | |
| 37 | | | | | | |
| 38 | | | | | | |
| 39 | | | | | | |
| 40 | | | | | | |
| 41 | | | | | | |
| 42 | | | | | | |
| 43 | | | | | | |
| 44 | | | | | | |
| 45 | | | | | | |
| 46 | | | | | | |
| 47 | | | | | | |
| 48 | | | | | | |
| 49 | | | | | | |
| 50 | | | | | | |

## Mediciones del generador (2026-12-06)

Corpus completo de PES 6 PAL (`ULES00476`), 237 unidades y 6.547 semillas:

| Escenario | Tiempo | Unidades/s | Nota |
| --- | --- | --- | --- |
| `taskset -c 0-3`, emision con `replace` O(n²) | 216 s (hasta 65) | 0,30 | nucleos pequenos; era la "regresion" aparente |
| Sin taskset, emision con `replace` O(n²) | 130 s | 1,82 | nucleos grandes |
| Sin taskset, emision O(n) | **27 s** | 8,8 | `lower_constant_gpr_writes` en una pasada |
| Sin taskset, A solo (sin la optimizacion) | 127 s | 1,87 | control de equivalencia |

La optimizacion de emision produce **salida byte a byte identica** (diff de las
237 unidades = 0). El `taskset` a los nucleos pequenos multiplica por ~6 el
tiempo: para medir rendimiento del generador, no usarlo; para el telefono en uso,
si.

### Unidades calientes con -O2 (2026-12-06)

El corpus se compila a `-O0` (14x mas rapido). El hilo `At3` ejecuta bucles
pesados de audio en codigo guest y a `-O0` consumia ~0,54 ms por despacho
(slice de 50.000 = 47 s). Optimizando solo las unidades 99 (0x088C0xxx), 93
(0x088BE000) y 15 (0x08823xxx) con `-O2`:

| Slice de 5.000 despachos del hilo At3 | Tiempo |
| --- | --- |
| corpus a -O0 | 2.696 ms |
| unidades calientes a -O2 | **145 ms** |

Arranque completo (3,5 M despachos host, con Present) **27 s**, sin
`PES6_SKIP_AT3`. La lista `PES6_AOT_FAST_UNITS` en `profiles/pes6/CMakeLists.txt`
permite anadir mas indices.

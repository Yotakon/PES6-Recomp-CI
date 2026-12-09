# Proceso de trabajo

Cadena completa del port y reglas de comunicación entre el corpus, GitHub
Actions y el host de Termux.

## Cadena

1. **CI `build-corpus` (corpus principal)**: con `source=elf` descarga
   `pes6_EBOOT.ELF` del release privado `corpus`, genera el corpus con
   `psp_recomp --auto` (base `0x08804000`; AOT por función, no por cubetas) sobre
   `profiles/pes6/analysis/pes6_semillas_auto.csv` y lo deja en
   `profiles/pes6/generated/`. Luego descarga `pes6_over.afs`, genera el AOT de
   los 23 overlays con el mismo `psp_recomp` nativo, compila `pes6_native` para
   **Android arm64-v8a con NDK y Vulkan** y publica el artefacto
   `pes6_native-android-arm64`.
2. **App Android** (`android/`): es solo el host jugable (ISO/carpeta -> jugar);
   ya no genera corpus. El `generated.zip` del release `corpus` queda como
   respaldo (`source=release`) y para el corpus local (`corpus-local`).
3. **Host local (Termux)**: descarga el artefacto, lo ejecuta con
   `assets/` (ELF, `0_text.afs`, `0_sound.afs`, `pes6_over.afs`), mide fallos con
   `PES6_MISSES` y aplica cambios de HLE/scheduler/GE.
4. **CI `android`** (se ejecuta en el repo público `Yotakon/pes6-recomp-ci`, ver
   «Compilación en el repo CI público»): compila el APK cuando cambian `android/`, los `src/ge`
   de presentación, `play.cpp`, `input.*`, el submódulo o el propio workflow.
   Cachea el AOT de overlays (por sha256 de `over.afs`) y los objetos AOT (por
   hash del corpus), verifica el APK y lo publica en un release por build
   (tag `app-v1.0.<run>`, título «PES 6 Recomp - 1.0.<run>», `versionCode` = número
   de run); los releases anteriores se conservan.
   **CI `ci`**: comprueba la cadena de host (sin corpus).
   **Concurrencia de `android`**: un push nuevo cancela el build en curso
   (y reemplaza al pendiente): un cambio de código obliga a recompilar, así que
   terminar un build obsoleto solo retrasa el siguiente.

## Compilación en el repo CI público

El APK **no se compila en este repo privado** (`Yotakon/PES6-Recomp`) sino en el
repo público **`Yotakon/pes6-recomp-ci`** («PES6-Recomp-CI»), donde GitHub Actions
no consume la cuota privada. El privado conserva los datos del juego y recibe los
APK.

```
privado (Yotakon/PES6-Recomp)          público (Yotakon/pes6-recomp-ci)
  release `corpus` (ELF, over.afs,  --> descarga con PRIVATE_REPO_TOKEN
  generated.zip)                         compila: psp_recomp -> AOT -> NDK -> APK
  releases `app-v1.0.<N>`          <-- publica con PRIVATE_REPO_TOKEN
```

- **Código**: el repo público es una copia del código (sin datos del juego, sin
  historial; primer commit «Código de PES6-Recomp»). La sincronización es manual:
  se copian los ficheros cambiados de un repo al otro y el build se dispara con el
  push al público (o con `workflow_dispatch`). Antes de trabajar en uno, traer lo
  que el otro tenga de más: los dos árboles deben quedar idénticos salvo lo de la
  siguiente lista.
- **Diferencias intencionadas** (solo `.github/`): el repo público solo tiene los
  workflows `android` y `ci` (el privado además `build-corpus`, `aot-auto` y
  `keystore`); en `android.yml` del público el corpus se descarga con
  `-R "$PRIV_REPO"` (`PRIV_REPO: Yotakon/PES6-Recomp`) y `GH_TOKEN` =
  `secrets.PRIVATE_REPO_TOKEN` (en el privado sería `GITHUB_TOKEN` y
  `$GITHUB_REPOSITORY`); el privado además dispara `pull_request`.
- **Secretos del repo público**: `PRIVATE_REPO_TOKEN` (acceso a releases del
  privado: lectura de `corpus`, escritura de `app-v*`) y `ANDROID_KEY` (JSON en
  base64 con keystore, alias y contraseña; sin él se compila debug, no
  reproducible).
- **Corpus**: nunca se commitea. `android.yml` descarga de `corpus` el
  `pes6_EBOOT.ELF` (regenera el AOT con `psp_recomp --auto` y las semillas del
  repo; si falta, usa `generated.zip`) y `pes6_over.afs` (AOT de overlays, cacheado
  por sha256). El ELF también se copia a los assets del APK.
- **Versión**: en el repo público `versionCode` = `GITHUB_RUN_NUMBER + 200`
  (para superar las builds hechas desde el privado) y `versionName` =
  `1.0.<versionCode>`; el release se llama `app-v1.0.<N>` en el **privado**
  («PES 6 Recomp - 1.0.<N>», asset `PES6-Recomp-1.0.<N>.apk`). Los releases
  anteriores no se borran; solo se rehace el del mismo tag si se reintenta el run.
- **Disparadores** (`paths`): `android/**` salvo `*.md`, `src/ge/ge_vulkan.*`,
  `src/ge/ge_present.*`, `profiles/pes6/host/play.cpp`, `profiles/pes6/host/input.*`,
  `third_party/PSPRecomp/**` y el propio workflow. Otros ficheros (p. ej.
  `hle_core.cpp`) **no** disparan build: tras subirlos hay que lanzar `android`
  con `workflow_dispatch` o tocar un fichero de la lista. Un push nuevo cancela el
  build en curso.
- **Flujo habitual**: 1) cambiar el código y probarlo; 2) copiarlo al repo
  público y hacer push; 3) esperar el release en el privado; 4) instalar el APK y
  mandar `Descargas/PES6Recomp_log.txt`.
- **Si Actions falla en 2-3 s** con «recent account payments have failed or your
  spending limit needs to be increased», es facturación de la cuenta (no del
  código): solo el titular la resuelve; mientras tanto no hay APK nuevo.

## Quién genera qué

| Artefacto | Quién | Entrada |
| --- | --- | --- |
| Corpus principal | CI `build-corpus` (`source=elf`) | `pes6_EBOOT.ELF` + `pes6_semillas_auto.csv` |
| Corpus local (alternativa) | App Android | ELF elegido + semillas del repo |
| AOT de overlays | CI (cacheado por tag y fuentes) | `pes6_over.afs` |
| `pes6_native` | CI | corpus + overlays |

## Entrada `source` de `build-corpus`

- `elf` (por defecto, recomendado): reproducible; usa el ELF de la release y las
  semillas del commit. Si el ELF no está en el release, cae solo a `release`.
- `release`: usa el `generated.zip` que sube la app. No regenera desde el ELF ni
  comprueba las semillas del commit; solo para probar un corpus concreto.

## Validación del corpus

Tras `psp_recomp --auto` el workflow exige que exista
`profiles/pes6/generated/generated_registry.cpp` y que haya **al menos 200
unidades/partes** (cuenta `generated_part_*.cpp`; el corpus vigente va en 17
partes con una función AOT por unidad, ver «Corpus AOT por función»). Imprime el
recuento y `auto_codegen_report.json`; si falta el registro o no llega al
mínimo, el job se para. El corpus y los overlays se compilan en el mismo job,
así que una rotura del generador aparece en CI.

## Corpus AOT por función

El corpus ya no son cubetas de 8 KB/2 KB (`generated_unit_*.cpp`, 234 unidades):
rompían la tabla de entradas y el troceado fijo no correspondía a ninguna
función. Ahora (submódulo `PSPRecomp` 2258d2d, `psp_recomp --auto`):

- **Una función AOT por unidad** (`psp_func_<addr>`), agrupadas en **partes**
  `generated_part_NNNN.cpp` (17 para el EBOOT) con un **índice de dos niveles**
  para resolver PC → función. Los overlays se generan con `--slug` por módulo y
  también en partes (`tools/extraer_overlays.py`, `verificar_aot.py` acepta
  corpus en partes).
- **Salidas útiles**: `generated_units.csv` (address, span, part, unit_index,
  file, name) y `auto_codegen_report.json` → `part_manifest` (tamaño y rango de
  cada parte). `tools/donde.py 0x08AB5ED8` dice si un PC es EBOOT u overlay, su
  `psp_func_<addr>` y la parte real que lo contiene.
- **Optimización**: `PES6_AOT_OPT` (por defecto `-O1`) para el EBOOT y los
  overlays; el `-O1` global con cubetas no terminaba en el runner. Las
  excepciones de `-O2` por unidad (`generated_unit_0099/0093/0015`) ya no
  existen: un perfil `[hot]` por unidad dirá qué funciones merecen `-O2`.
- **Consecuencias**: un `[miss]` ya no depende de la cubeta; el PC de un fallo se
  resuelve con `donde.py`. La clave de caché de objetos AOT cubre ahora el ELF,
  `over.afs`, el submódulo, las semillas y el CMake, no el número de unidades.

## Cuándo hace falta corpus nuevo

- **Semillas** (`pes6_semillas_auto.csv`) o destinos de tabla: basta el commit;
  CI regenera en el siguiente build. Para usar la app en local hay que regenerar
  el `generated.zip` y subirlo.
- **Generador** (`third_party/PSPRecomp`, `--auto`): CI regenera con el código
  nuevo en el siguiente build; no hay que subir corpus.
- **ELF o tag nuevos**: indicar en el `tag` el release que los contiene.
- **No** hace falta para cambios de host (`host/*.cpp`, `src/ge/*`) ni de app.

## Avisos

Cada cambio de host se informa con: qué y por qué, commit, build (run y
resultado), prueba arm64 (despachos, hilos, errores, `[ovl]`, frames) y siguiente
paso.

## Estado (2026-12-07)

- Corpus principal generado en CI: 17 partes (una función AOT por unidad) y **6.632 semillas**
  (`pes6_semillas_auto.csv`, incluye destinos de tabla). El corpus sin esas
  semillas reproduce el nulo de GE en `0x08AA2EA4`.
- Runtime: scheduler cooperativo, semáforos, delays y **vblank a 60 Hz**;
  verificado 20M despachos con 5 hilos.
- Overlays: 23 módulos AOT compilados en el APK; el hook de montaje de `MWo3`
  y el dispatcher `(overlay_id, pc)` están; falta probarlos en dispositivo.
- GE: HLE de los 11 NID, decodificador, raster CPU de depuración y backend
  Vulkan con swapchain Android; falta el renderizado real.
- Primeras pruebas en moto g100 (Android 12): arranca, sin cierres tras los
  arreglos de pila e `sceDisplayGetVcount`; el log queda en
  `Descargas/PES6Recomp_log.txt` (ver ESTADO.md).

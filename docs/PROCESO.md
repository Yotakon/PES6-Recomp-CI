# Proceso de trabajo

Cadena completa del port y reglas de comunicación entre el corpus, GitHub
Actions y el host de Termux.

## Cadena

1. **CI `build-corpus` (corpus principal)**: con `source=elf` descarga
   `pes6_EBOOT.ELF` del release privado `corpus`, genera el corpus con
   `psp_recomp --auto` (base `0x08804000`, unidad 8 KB) sobre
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
4. **CI `android`**: compila el APK cuando cambian `android/`, los `src/ge`
   de presentación, `play.cpp`, `input.*`, el submódulo o el propio workflow.
   Cachea el AOT de overlays (por sha256 de `over.afs`) y los objetos AOT (por
   hash del corpus), verifica el APK y lo publica en un release por build
   (tag `app-v1.0.<run>`, título «PES 6 Recomp - 1.0.<run>», `versionCode` = número
   de run); los releases anteriores se conservan.
   **CI `ci`**: comprueba la cadena de host (sin corpus).
   **Concurrencia de `android`**: un push nuevo cancela el build en curso
   (y reemplaza al pendiente): un cambio de código obliga a recompilar, así que
   terminar un build obsoleto solo retrasa el siguiente.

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
unidades** `generated_unit_*.cpp` (el corpus vigente tiene 234). Imprime el
recuento y `auto_codegen_report.json`; si falta el registro o no llega al
mínimo, el job se para. El corpus y los overlays se compilan en el mismo job,
así que una rotura del generador aparece en CI.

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

- Corpus principal generado en CI: 234 unidades y **6.632 semillas**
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

# Proceso de trabajo

Cadena completa del port y reglas de comunicación entre la app, GitHub Actions y
el host de Termux.

## Cadena

1. **App Android** (`android/`): descifra nada, recibe el ELF ya descifrado, pide
   las semillas al repo (`profiles/pes6/analysis/pes6_semillas_auto.csv`), genera
   el corpus con `psprecomp --auto` (unidad 8 KB), lo comprime en
   `generated.zip`, lo sube al release `corpus` y lanza `build-corpus.yml`.
2. **CI `build-corpus`**: descarga `generated.zip` y `pes6_over.afs`, genera el
   AOT de los 23 overlays con `psprecomp` nativo, compila `pes6_native` para
   **Android arm64-v8a con NDK y Vulkan** y publica el artefacto
   `pes6_native-android-arm64`.
3. **Host local (Termux)**: descarga el artefacto, lo ejecuta con
   `assets/` (ELF, `0_text.afs`, `0_sound.afs`, `pes6_over.afs`), mide fallos con
   `PES6_MISSES` y aplica cambios de HLE/scheduler/GE.
4. **CI `android`**: compila el APK cuando cambia `android/`.
   **CI `ci`**: comprueba la cadena de host (sin corpus).

## Cuándo hace falta corpus nuevo

- Cambios en el generador (`third_party/PSPRecomp`, `--auto`).
- Cambios en semillas (`pes6_semillas_auto.csv`) o destinos de tabla.
- Cambios en el análisis de overlays.

**No** hace falta para cambios de host (`host/*.cpp`, `src/ge/*`) ni de app.

## Avisos

Cada cambio de host se informa con: qué y por qué, commit, build (run y
resultado), prueba arm64 (despachos, hilos, errores, `[ovl]`, frames) y siguiente
paso.

## Estado (2026-12-06)

- Corpus válido: 234 unidades, **6.537 semillas** (incluye 1.255 destinos de
  tabla). El corpus sin esas semillas reproduce el nulo de GE en `0x08AA2EA4`.
- Runtime: scheduler cooperativo, semáforos, delays y **vblank a 60 Hz**;
  verificado 20M despachos con 5 hilos.
- Overlays: 23 módulos AOT; hook `registrar_overlay_aot` al montar `MWo3`.
- GE: HLE de los 11 NID, decodificador de una palabra por comando y backend
  Vulkan en curso (swapchain/Presenter).

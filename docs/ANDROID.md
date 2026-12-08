# App Android (PES 6 Recomp)

App jugable (SDL3 + Vulkan + AAudio), `com.yotakon.pes6recomp` (versión 1.0.<run de CI>). Ver
`android/README.md` para la arquitectura y la carga de ISO/carpeta.

## Corpus

El corpus AOT **no se genera en el telefono**. Lo produce GitHub Actions:

1. `build-corpus.yml` (`source=elf`) genera el corpus con `psp_recomp --auto`
   desde `pes6_EBOOT.ELF` (release privada `corpus`) y las semillas
   versionadas en `profiles/pes6/analysis/pes6_semillas_auto.csv`.
2. `android.yml` descarga ese mismo release (`pes6_EBOOT.ELF`, `pes6_over.afs`,
   `generated.zip` si hace falta), genera/valida el AOT de overlays y compila
   un unico APK jugable (`libpes6play.so`).

La app es solo el host jugable: `GameActivity` es el launcher (el primer arranque
pide ISO/carpeta y copia los datos a `filesDir/assets`; sin generador de corpus,
sin cliente de GitHub, sin AppCompat/Material). El ELF descifrado viaja dentro
del APK.

## Publicación y diagnóstico

- El APK firmado sale del workflow `android` **del repo público `Yotakon/pes6-recomp-ci`** (ver PROCESO.md, «Compilación en el repo CI público») y se publica en un release por
  build (`app-v1.0.<run>`, «PES 6 Recomp - 1.0.<run>»); los anteriores se
  conservan. GitHub cambia los espacios del nombre de fichero por puntos, así
  que el asset es `PES6-Recomp-1.0.<run>.apk` con etiqueta «PES6 Recomp - 1.0.<run>.apk».
- Un push nuevo cancela el build en curso (ver PROCESO.md).
- La app escribe `Descargas/PES6Recomp_log.txt` con estado, cierres (señal y
  backtrace nativo), la ejecución anterior y las trazas `[seq]`, `[hle-stub]`
  y `[miss]`; se analiza con `tools/leer_log.py` y `tools/misses_desde_log.py`.
- El icono se regenera con `tools/generar_icono.py` (aro simétrico, dentro de la
  zona segura del icono adaptable).

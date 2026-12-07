# App Android (PES 6 Recomp)

App jugable (SDL3 + Vulkan + AAudio), `com.yotakon.pes6recomp` v1.0.0. Ver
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

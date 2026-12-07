# App Android (PES6 Recomp)

App jugable (SDL3 + Vulkan + AAudio). Ver `android/README.md` para la
arquitectura y la carga de ISO/carpeta.

## Corpus

El corpus AOT **no se genera en el telefono**. Lo produce GitHub Actions:

1. `build-corpus.yml` (`source=elf`) genera el corpus con `psp_recomp --auto`
   desde `pes6_EBOOT.ELF` (release privada `corpus`) y las semillas
   versionadas en `profiles/pes6/analysis/pes6_semillas_auto.csv`.
2. `android.yml` compila el APK con ese corpus (`libpes6play.so`).

Se eliminaron del APK el generador JNI (`libpes6recomp.so`), el cliente de
GitHub, el empaquetado `generated.zip` y las pestanas Generar/GitHub.

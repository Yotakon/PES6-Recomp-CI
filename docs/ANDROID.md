# App Android (PES6 Recomp Builder)

App para generar el corpus AOT con **`psp_recomp --auto`** en el telefono y
subirlo a GitHub para que Actions compile `pes6_native`.

## Flujo

1. **Elegir EBOOT.ELF** descifrado (el mismo que usa el host).
2. **Generar AOT (`--auto`)**: ejecuta el generador real del framework
   (`third_party/PSPRecomp/tools/codegen_main.cpp`) dentro de la app via JNI,
   con `load_base=0x08804000` y `unit_span=0x20000`. Salida en el
   almacenamiento privado de la app (`files/generated`).
3. **Subir corpus y compilar**: empaqueta `generated/*` en `generated.zip`, lo
   sube como asset de la release del tag indicado (por defecto `corpus`) y lanza
   `build-corpus.yml` con `workflow_dispatch`. El APK/binario queda en
   *Actions > build-corpus > Artifacts*.

El token de GitHub se guarda en `SharedPreferences` privadas de la app. Usa un
token fine-grained limitado a `Contents: read/write` y `Actions: write` sobre
este repositorio; revocalo cuando no lo uses.

## Por que la compilacion va a Actions

Empaquetar un compilador C++20 para Android (clang + libLLVM + libc++ +
sysroot) ocupa ~300 MB y el juego todavia no tiene capa de plataforma (GE,
audio, `sceMpeg`, host SDL3). La app genera el corpus (segundos/minutos) y
Actions compila `pes6_native` con el toolchain de siempre. Cuando exista el host
Android, el mismo workflow podra producir el APK jugable.

## Compilar la app

```sh
gradle -p android assembleDebug
```

El workflow `.github/workflows/android.yml` compila el APK debug en cada push
que toque `android/`.

## Requisitos

- `arm64-v8a` (el generador corre nativo en el telefono).
- El ELF descifrado, no el `EBOOT.BIN`.
- Repositorio privado: el corpus es codigo derivado del juego y no debe
  publicarse.

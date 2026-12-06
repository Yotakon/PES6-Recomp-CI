# App Android (PES6 Recomp Builder)

App para generar el corpus AOT con **`psp_recomp --auto`** en el telefono y
subirlo a GitHub para que Actions compile `pes6_native`.

## Flujo

1. **Elegir EBOOT.ELF** descifrado (el mismo que usa el host).
2. **Generar AOT (`--auto`)**: ejecuta el generador real del framework
   (`third_party/PSPRecomp/tools/codegen_main.cpp`) dentro de la app via JNI,
   con `load_base=0x08804000` y `unit_span=0x2000` (unidades de 8 KB, el mismo
   troceado que el corpus de 233 unidades). Salida en el almacenamiento privado
   de la app (`files/generated`).
3. **Subir corpus y compilar**: empaqueta `generated/*` en `generated.zip`, lo
   sube como asset de la release del tag indicado (por defecto `corpus`) y lanza
   `build-corpus.yml` en la rama indicada (por defecto `main`; mientras la app
   no este fusionada, usa `app-android`). El APK/binario queda en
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

## Memoria de --auto

El analisis global guardaba un `FunctionAnalysis` por semilla y el asignador de
bionic retenia toda la memoria liberada: el proceso llegaba a **6,25 GB de
RSS**. El fork ahora no conserva los cuerpos (solo la union de etiquetas) y
purga el allocator cada 64 semillas: el heap en uso baja a ~60 MB y el pico de
RSS a ~1 GB, asi que cabe en el telefono y en el runner de 8 GB. Detalle en
`docs/HALLAZGOS.md`.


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

## Interfaz e icono

La app usa Material 3 (`Theme.Material3.DayNight`), con dos pestanas (Generar y
GitHub), tarjetas, selector de unidad (8/16/32/128 KB, por defecto 8 KB) y tema
claro/oscuro desde la barra. El icono es adaptativo: fondo con degradado azul y
la marca PSP Recomp Fork en la capa foreground, dentro de la zona segura; el
launcher aplica su mascara (circulo, squircle, cuadrado redondeado, etc.). Para
Android < 8 hay PNG normales y redondos en `mipmap-*dpi`.

## Semillas y corpus viejo

La app trae `assets/pes6_semillas_auto.csv` como respaldo y, si hay token,
descarga `profiles/pes6/analysis/pes6_semillas_auto.csv` de la rama configurada.
Si el respaldo esta desincronizado (paso con 0.3.7: 6.274 semillas frente a las
6.537 del repo) y la descarga falla, el corpus sale con semillas viejas y mas
instrucciones de la cuenta (7.854 semillas / 356.774 PCs en vez de 6.537 /
~300k). Desde 0.3.8 el respaldo se sincroniza con el repo, la descarga usa el
`ref` elegido y solo se acepta si trae al menos tantas semillas como el
respaldo. Ademas el directorio de salida se borra recursivamente antes de
generar.

### Datos sin actualizar la app

Las semillas se descargan del repo en cada generacion (con el token) y se
cachean en `files/pes6_semillas_auto.csv`; si la descarga falla se usa la cache
y solo en el primer arranque se cae al asset empaquetado. Para los overlays,
la app deja elegir `pes6_over.afs` una vez, lo guarda y lo sube a la release
junto a `generated.zip`; el CI ya lo descarga. Asi los datos (semillas y AFS)
pueden cambiar sin publicar un APK nuevo. El generador nativo (`psp_recomp`)
sigue siendo codigo dentro del APK: si cambia su CLI o el analisis, si hace
falta actualizar la app.

# App Android: PES 6 Recomp

Una sola app, un solo uso: **elegir ISO/carpeta -> extraer al almacenamiento
privado -> jugar**. No genera corpus ni overlays (eso lo hace CI).

- `applicationId` / `namespace`: `com.yotakon.pes6recomp`
- `versionCode` = número de run de CI y `versionName "1.0.<run>"` (en local, 1 y "1.0.0")
- Una activity: `GameActivity` (SDL3, landscape, launcher)
- Solo `arm64-v8a`; Vulkan 1.1; Android 8+ (minSdk 26)

## Flujo

```
GameActivity (Kotlin, extiende org.libsdl.app.SDLActivity)
  |  primera vez: dialogo ISO / Carpeta
  |  AssetPreparer -> filesDir/assets (nunca almacenamiento compartido)
  |  TouchPadView -> nativeSetButtons(mask)
  v
libpes6play.so (host nativo)
  SDL_main: ventana SDL3 512x272 + Presenter Vulkan
  scheduler cooperativo + HLE del perfil pes6 + AAudio
```

### Datos que se copian

| Fichero | Origen |
| --- | --- |
| `0_sound.afs` | ISO `PSP_GAME/USRDIR` o carpeta |
| `0_text.afs` | ISO `PSP_GAME/USRDIR` o carpeta |
| `e_text.afs` | ISO `PSP_GAME/USRDIR` o carpeta |
| `over.afs` (o `pes6_over.afs`) | ISO `PSP_GAME/USRDIR` o carpeta |
| `pes6_EBOOT.ELF` | incluido en el APK (la ISO solo trae `EBOOT.BIN` cifrado) |
| `pes6.pmf` | opcional, si aparece |

- **ISO 9660**: `Iso9660.kt` lee la ISO de forma posicional por `FileChannel`
  (sector 2048) y extrae solo esas entradas. No soporta UDF/CSO.
- **Carpeta SAF**: se elige `PSP_GAME/USRDIR` (o la raiz del disco) y se recorre
  hasta 8 niveles buscando los nombres.
- Antes de copiar se comprueba el espacio libre en `filesDir` y se avisa si no
  cabe (0_text.afs ocupa ~640 MB).
- Los datos ya extraidos se reutilizan en arranques posteriores; si falta algo,
  se vuelve a pedir la ISO/carpeta.

## Controles

- Dpad a la izquierda; cruz/circulo/cuadrado/triangulo a la derecha; L/R arriba;
  SELECT/START abajo. Multitouch real.
- Mascara PSP: select `0x1`, start `0x8`, dpad `0x10/0x20/0x40/0x80`, L/R
  `0x100/0x200`, triangulo `0x1000`, circulo `0x2000`, cruz `0x4000`,
  cuadrado `0x8000`.
- Un gamepad SDL se mapea al mismo estado.

## Compilar

El APK jugable lo compila el workflow `android` (no hace falta Gradle local):

1. Descarga del release privado `corpus`: `pes6_EBOOT.ELF`, `pes6_over.afs` y,
   si hace falta, `generated.zip`.
2. Genera el corpus AOT (`psp_recomp --auto`) y el AOT de los overlays.
3. Copia el ELF descifrado a `android/app/src/main/assets/` para empaquetarlo.
4. Compila `assembleRelease` firmado con el secreto `ANDROID_KEY` (si falta, cae
   a debug) y sube el artefacto `pes6-apk-juego`.

Verificaciones del CI: APK > 20 MB, `lib/arm64-v8a/libpes6play.so`,
`assets/pes6_EBOOT.ELF`, `versionCode`/`versionName` del run, label `PES 6 Recomp`, activity
`GameActivity`, iconos en varias densidades y `.so` sin secciones `.debug_*`.

### SDL3

`android/app/src/main/cpp/CMakeLists.txt` descarga SDL3 **3.4.22** por
`FetchContent` con SHA256 fijo. Las clases Java de `org.libsdl.app` estan
copiadas de esa version (licencia zlib, cabeceras originales) y no forman parte
de la app: son el pegamento oficial de SDL3. El release compila con `-O2 -g0`
(RelWithDebInfo sin simbolos) para que el APK no herede cientos de MB de debug.

## Diagnostico

- Log en `Descargas/PES6Recomp_log.txt`: `[app]` (estado Kotlin), `[crash]`
  (excepciones y senales nativas con backtrace), la ejecucion anterior, `[seq]`,
  `[hle-stub]` y `[miss]`. Analizarlo con `tools/leer_log.py` y
  `tools/misses_desde_log.py`.
- El host corre en un hilo de 512 MB (el encadenado AOT desbordaba la pila de
  `SDL_main`).
- El APK se publica en un release por build (`app-v1.0.<run>`); un push nuevo cancela
  el build en curso (ver `docs/PROCESO.md`).

## Limitaciones

- Solo ISO 9660 de PSP; no UDF/CSO.
- Si el `over.afs` del usuario no coincide con el del release `corpus`, el AOT
  de overlays no encaja y el juego se para con `PC sin recompilar`.
- La superficie Vulkan puede perderse al volver de segundo plano; el host la
  recrea en el siguiente evento de ventana.
- Audio AAudio bloqueante: si el dispositivo no da 2 canales, queda en silencio.
- Todavia no es jugable: el GE solo tiene raster CPU de depuracion y los
  overlays no se han verificado en dispositivo.
- Sin mando fisico, sticks ni L2/R2 (pendiente tras la 1.0.0).

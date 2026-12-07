# App Android: generador de corpus + modo jugar (SDL3)

La app tiene dos partes:

1. **Generar** (pestana existente): `libpes6recomp.so` expone `psp_recomp --auto`
   por JNI para crear el corpus en el telefono (`files/generated`).
2. **Jugar** (nueva): `PlayActivity` + `libpes6play.so`. SDL3 crea la ventana de
   512x272, el Presenter Vulkan presenta el framebuffer del guest y el scheduler
   del host corre en el hilo de SDL. AAudio reproduce el audio del juego.

La app nunca escribe datos del juego en almacenamiento compartido: todo se
copia/extrae a `filesDir/assets`.

## Arquitectura

```
PlayActivity (Java, extiende org.libsdl.app.SDLActivity)
  |  superficie + eventos (SDLActivity/SDLSurface de SDL3)
  |  overlay TouchPadView -> PlayActivity.nativeSetButtons(mask)
  v
libpes6play.so
  SDL_main: SDL_CreateWindow(SDL_WINDOW_VULKAN)
            ANativeWindow* -> Presenter.init(512x272, window)
            bucle: pump SDL + slices del scheduler cooperativo
  Presenter (src/ge/ge_present.cpp)
            VulkanOffscreen(..., native_window)
            vkCreateAndroidSurfaceKHR + swapchain -> blit del frame
  Runtime + HLE del perfil pes6
  input.cpp -> estado atomico leido por sceCtrlReadBufferPositive
  AAudio (profiles/pes6/host/audio_device.cpp)
```

- **Headless sigue igual**: `VulkanOffscreen` con `native_window=0` usa la
  superficie headless de siempre; los tests `ge_vk_*` no cambian.
- **Superficie**: `src/ge/ge_vulkan.cpp` elige el formato de swapchain antes de
  crear la imagen de color y usa ese mismo formato (blit sin conversion), y
  elige una cola con soporte de present si existe. Es el unico cambio en
  `src/ge` y esta documentado en `docs/ESTADO.md`.
- **Input**: `profiles/pes6/host/input.cpp` re-registra `sceCtrl` despues del
  core HLE (`register_hle` reemplaza la entrada), sin tocar `hle_core.cpp`.
  Mascara PSP: select 0x1, start 0x8, dpad 0x10/0x20/0x40/0x80, L/R
  0x100/0x200, triangulo 0x1000, circulo 0x2000, cruz 0x4000, cuadrado 0x8000.
- **Touch**: `TouchPadView` dibuja dpad, cruz/circulo/cuadrado/triangulo, L/R y
  select/start. Multitouch real; los dedos fuera de un boton no se consumen y
  llegan a SDL. Un gamepad SDL se mapea al mismo estado (`pes6_set_gamepad_buttons`).
- **Assets**: el HLE abre rutas relativas `assets/...`; el host hace `chdir`
  a `filesDir` y busca `assets/pes6_EBOOT.ELF`, `0_sound.afs`, `0_text.afs`,
  `e_text.afs`, `pes6.pmf` y `over.afs`.

## Datos del juego (nunca en el repositorio)

La app acepta:

- **Carpeta SAF** (recomendado): elige `PSP_GAME/USRDIR`. `AssetPreparer`
  recorre el arbol (hasta 6 niveles, tambien desde la raiz del disco) y copia
  solo los ficheros necesarios a `filesDir/assets`. Tambien reutiliza el ELF
  que haya dejado la pestana Generar en `files/pes6_EBOOT.ELF`.
- **ISO 9660** (`ACTION_OPEN_DOCUMENT`): `Iso9660.kt` lee la ISO por
  `FileChannel` posicional (sin copiarla) y extrae `PSP_GAME/USRDIR/*` y, si
  existe descifrado, `PSP_GAME/SYSDIR/EBOOT.ELF`.
- **ELF suelto**: boton "Elegir ELF" cuando solo falta ese fichero.

Si falta algo, se muestra un dialogo con la lista exacta de ficheros. La ISO
original de PES 6 trae el EBOOT cifrado: hay que aportar el `pes6_EBOOT.ELF`
descifrado (el mismo del host/CI).

`0_text.afs` ocupa cientos de MB; la copia necesita ese espacio libre en el
almacenamiento privado de la app.

## Compilar el APK

### Solo host/shell (rapido, valida SDL3 + Vulkan + input)

```sh
gradle -p android assembleDebug
```

El workflow `android` lo hace en cada push que toque `android/`,
`src/ge/ge_present.*`, `src/ge/ge_vulkan.*` o el host nuevo. Sin corpus el APK
arranca la ventana y el overlay tactil, pero muestra:

> Este APK no incluye el corpus AOT...

### APK jugable (con corpus AOT)

El corpus es codigo derivado del juego y vive en el release privado `corpus`
(`generated.zip`); no se commitea.

```sh
gh release download corpus --pattern generated.zip --clobber
mkdir -p profiles/pes6/generated
unzip -q -o generated.zip -d profiles/pes6/generated
gradle -p android assembleRelease
```

En CI:

```
Actions > android > Run workflow
  corpus_tag: corpus
```

Ese job descarga `generated.zip`, lo descomprime en
`profiles/pes6/generated` (ignorado por git) y compila `libpes6play.so` con las
234 unidades AOT a `-O0` (unidades 99/93/15 a `-O2`, igual que el perfil de
escritorio). El artifact se llama `pes6-apk-juego`; sin `corpus_tag` se llama
`pes6-apk-host`.

Requisitos del runner: NDK r27c, CMake/Ninja, `glslang-tools` (los shaders GE
se compilan en el build con `tools/spirv_embed.py`) y Java 17.

### SDL3

`android/app/src/main/cpp/CMakeLists.txt` descarga SDL3 **3.4.22** por
`FetchContent` con SHA256 fijo. Las clases Java de `org.libsdl.app`
(`SDLActivity`, `SDLSurface`, HID, audio...) estan copiadas de esa misma
version en `android/app/src/main/java/org/libsdl/app/` (licencia zlib, cabeceras
originales). Solo se compila `SDL3-shared`; tests y ejemplos estan desactivados.

## Controles

- Dpad a la izquierda; cruz/circulo/cuadrado/triangulo a la derecha; L/R
  arriba; SELECT/START abajo en el centro.
- Gamepad Bluetooth/USB: A=cruz, B=circulo, X=cuadrado, Y=triangulo, LB/RB=L/R,
  Back/Start=Select/Start, dpad.
- La barra de estado superior se oculta al arrancar el juego y vuelve a mostrar
  errores (PC sin recompilar, superficie perdida, etc.).

## Limitaciones conocidas

- **Superficie perdida**: al volver de segundo plano Android puede destruir la
  `Surface`; el host recrea el Presenter en el siguiente evento de ventana. Si
  el driver no recupera, se ve negro hasta reiniciar la activity.
- **Overlays**: el APK jugable usa el stub de overlays si no se genera su AOT
  (`profiles/pes6/overlays/generated`, necesita `pes6_over.afs`). Sin ese
  corpus el juego se detiene en la primera funcion de overlay no recompilada y
  lo muestra en la barra de estado.
- **ISO**: solo ISO 9660 plano (sector 2048), no UDF/CSO.
- **Audio**: AAudio bloqueante con timeout 0, igual que el host de escritorio;
  si el dispositivo no da 2 canales, queda en silencio.
- **Rendimiento**: el corpus se compila a `-O0` para que el APK se pueda
  construir; en telefono eso limita los FPS. Las unidades calientes ya van a
  `-O2`.

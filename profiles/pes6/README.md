# Perfil `pes6` (PES 6 PSP, PAL ULES00476)

Perfil propio sobre el framework **PSPRecomp** (MIT), fork `Yotakon/PSPRecomp`
fijado en el submodulo `third_party/PSPRecomp` al commit `72e0642` (rama
`pes6-integrado`; el analisis inicial se hizo sobre `cd5dad6`, base `f6e7d415`).
No se usa ningún perfil de otro
juego ni código ya recompilado de terceros.

## Contenido

| Ruta | Qué es |
| --- | --- |
| `config/pes6_ules00476.toml` | Identidad del título, base de carga y politica |
| `analysis/pes6_functions.csv` | 5.738 funciones descubiertas por `psp_analyze` |
| `analysis/pes6_functions_aot.csv` | 4.420 funciones dentro de `.text` y soportadas |
| `analysis/pes6_prologos_hueco.csv` | 1.109 prólogos fuera del corpus (con evidencia) |
| `analysis/pes6_prologos_verificados.csv` | 233 de esos 1.109 con referencia estática |
| `analysis/pes6_imports.csv` | 229 NID con nombre y dirección de stub |
| `analysis/pes6_nids_resueltos.csv` | 225 NID con nombre extraídos de pspsdk |
| `host/main.cpp` | Bootstrap: carga el ELF, registra el AOT y puede ejecutar |
| `host/hle_audio.cpp` | HLE de sceAudio, sceSasCore y sceAtrac3plus; sink PCM |
| `host/audio_device.cpp` | Salida AAudio del dispositivo (Android API 26+) |
| `host/hle_extra.cpp` | ModuleMgr, sceUtility (guardado) y sceMpeg |
| `scripts/generar_aot.sh` | Generación por lotes (convierte `instructions` a `size` y limpia el registro) |
| `generated/` | Corpus AOT (derivado del juego, **ignorado por git**) |
| `overlays/` | Subsistema de overlays `MWo3`: análisis, AOT por módulo y registro |

## Cadena

```sh
# 1. framework (una vez)
cmake -S third_party/PSPRecomp -B build/psprecomp -G Ninja -DPSPRECOMP_PROFILE=""
ninja -C build/psprecomp psp_analyze psp_recomp

# 2. análisis
mkdir -p build/pes6/analysis
build/psprecomp/psp_analyze assets/pes6_EBOOT.ELF build/pes6/analysis/report.json

# 2b. filtro (.text real: 0x08804000-0x08998A0C)
python3 tools/filtrar_funciones.py profiles/pes6/analysis/pes6_functions.csv \
        profiles/pes6/analysis/pes6_functions_aot.csv 0x08804000 0x08998A0C

# 2c. prólogos de hueco: tablas, punteros en .data e inmediatos
python3 tools/tablas_salto.py assets/pes6_EBOOT.ELF \
        --known profiles/pes6/analysis/pes6_functions_aot.csv \
        --out profiles/pes6/analysis/pes6_prologos_hueco.csv \
        --verified profiles/pes6/analysis/pes6_prologos_verificados.csv \
        --merge build/pes6/analysis/pes6_functions_aot_plus.csv

# 2d. destinos de las tablas de salto (bloques internos: 1.255 filas,
#     276 direcciones unicas). Se registran en el wrapper de su funcion.
python3 tools/tablas_salto.py assets/pes6_EBOOT.ELF \
        --known profiles/pes6/analysis/pes6_functions_merge.csv \
        --tablas-csv profiles/pes6/analysis/pes6_tablas_destinos.csv

# 2e. nombres de NID desde los stubs de pspsdk
python3 tools/nids_pspsdk.py ~/kbuild/pspdev/psp/sdk/lib/libpspmpeg.a \
        ~/kbuild/pspdev/psp/sdk/lib/libpsputility.a \
        ~/kbuild/pspdev/psp/sdk/lib/libpspuser.a \
        --filter profiles/pes6/analysis/pes6_imports.csv \
        --out profiles/pes6/analysis/pes6_nids_resueltos.csv

# 3. AOT por lotes de 300 (convierte el CSV y quita el registro duplicado)
#    corpus base:
profiles/pes6/scripts/generar_aot.sh
#    o con los 233 verificados:
# profiles/pes6/scripts/generar_aot.sh assets/pes6_EBOOT.ELF \
#     build/pes6/analysis/pes6_functions_aot_plus.csv

# 4. binario (en el movil, -O0)
cmake -S . -B build/all -G Ninja -DCMAKE_BUILD_TYPE=Release
ninja -C build/all -j2 pes6_native

# 5. info
build/all/pes6/pes6_native assets/pes6_EBOOT.ELF
```

`-O1` tarda 6m36 por lote en el teléfono y dispara el consumo; se deja `-O0`
para el bring-up y se subirá la optimización en CI o en un PC.

`generar_aot.sh` pasa el CSV de tablas a `tools/preparar_csv_aot.py` (extiende
la función contenedora si el bloque queda tras el último `jr`) y a
`tools/registro_aot.py --tablas` (da de alta cada destino en el wrapper de su
función). Así un `jr` por tabla vuelve al dispatcher con una función registrada
y no hace falta ningún parche nativo.

El estado real (fallos corregidos, cobertura, overlays y plan) está en
[`docs/ESTADO.md`](../../docs/ESTADO.md).

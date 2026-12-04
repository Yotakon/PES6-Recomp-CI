# Perfil `pes6` (PES 6 PSP, PAL ULES00476)

Perfil propio sobre el framework **PSPRecomp** (MIT), fijado en el submodulo
`third_party/PSPRecomp` al commit `f6e7d415`. No se usa ningún perfil de otro
juego ni código ya recompilado de terceros.

## Contenido

| Ruta | Qué es |
| --- | --- |
| `config/pes6_ules00476.toml` | Identidad del título, base de carga y politica |
| `analysis/pes6_functions.csv` | 5.738 funciones descubiertas por `psp_analyze` |
| `analysis/pes6_imports.csv` | 229 NID con nombre y dirección de stub |
| `host/main.cpp` | Bootstrap: carga el ELF, registra el AOT y puede ejecutar |
| `scripts/generar_aot.sh` | Generación por lotes (pico de CPU bajo) |
| `generated/` | Corpus AOT (derivado del juego, **ignorado por git**) |

## Cadena

```sh
# 1. framework (una vez)
cmake -S third_party/PSPRecomp -B build/psprecomp -G Ninja -DPSPRECOMP_PROFILE=""
ninja -C build/psprecomp psp_analyze psp_recomp

# 2. análisis
mkdir -p build/pes6/analysis
build/psprecomp/psp_analyze assets/pes6_EBOOT.ELF build/pes6/analysis/report.json

# 3. AOT por lotes de 300 (unos 9 s los 20 lotes)
profiles/pes6/scripts/generar_aot.sh

# 4. binario (en el movil, -O0: ~28 s por lote)
cmake -S . -B build/all -G Ninja -DCMAKE_BUILD_TYPE=Release
ninja -C build/all -j1 pes6_native

# 5. info
build/all/pes6/pes6_native assets/pes6_EBOOT.ELF
```

`-O1` tarda 6m36 por lote en el teléfono y dispara el consumo; se deja `-O0`
para el bring-up y se subirá la optimización en CI o en un PC.

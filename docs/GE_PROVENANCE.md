# Procedencia del trabajo GE

`PES6-Recomp` es MIT. El subsistema GE (`src/ge/`, `profiles/pes6/host/ge_hle.cpp`)
se escribe desde cero. Este documento deja constancia de qué se consultó y con
qué regla, igual que `third_party/PSPRecomp/docs/SOURCE_PROVENANCE.md`.

## Regla

- **Sí** se usan hechos, documentación y comportamiento observable.
- **No** se copia ni se adapta código de proyectos con licencia incompatible.
  En particular, PPSSPP es GPL-2.0-or-later y no se importa en este repositorio.
- Cuando una tabla (por ejemplo, ids de comando del GE) se pueda obtener del
  propio juego, se obtiene de sus listas y no de otro proyecto.

## Referencias usadas

| Referencia | Licencia | Qué se tomó |
| --- | --- | --- |
| pspsdk `pspge.h` y `src/ge/sceGe_user.S` | BSD 3-clause | Nombres y NID de `sceGe_user`, firmas y estructuras (`PspGeContext`, `PspGeCallbackData`, `PspGeListArgs`) |
| Observación del propio ejecutable (`psp_analyze`, corpus AOT) | — | Qué NID importa PES 6 y desde qué stubs se llaman |
| Volcados de listas del propio juego (`PES6_GE_DUMP`) | — | Estructura y frecuencia real de comandos |

PPSSPP se usa solo como **oráculo de comportamiento**: ejecutar la ISO y
comparar píxeles/estado. No se lee su código para escribir el nuestro.

## NID de `sceGe_user` que importa PES 6 (11)

| NID | Función | Uso en G0 |
| --- | --- | --- |
| `0x1F6752AD` | `sceGeEdramGetSize` | devuelve 2 MB |
| `0xE47E40E4` | `sceGeEdramGetAddr` | devuelve `0x04000000` |
| `0xAB49E76A` | `sceGeListEnQueue` | volcado + estadisticas + id |
| `0x1C0D95A6` | `sceGeListEnQueueHead` | idem |
| `0xE0D68148` | `sceGeListUpdateStallAddr` | registra stall |
| `0x03444EB4` | `sceGeListSync` | devuelve 0 (procesado sincrono) |
| `0xB287BD61` | `sceGeDrawSync` | devuelve 0 |
| `0xB448EC0D` | `sceGeBreak` | devuelve 0 |
| `0x4C06E472` | `sceGeContinue` | devuelve 0 |
| `0xA4FC06A4` | `sceGeSetCallback` | id ficticio |
| `0x05DB22CE` | `sceGeUnsetCallback` | devuelve 0 |

PES 6 **no** importa `sceGeListDeQueue`, `sceGeGetCmd`, `sceGeGetMtx`,
`sceGeSaveContext`, `sceGeRestoreContext`, `sceGeGetStack`,
`sceGeEdramSetAddrTranslation` ni `sceGeEdramSetSize`.

## Pendiente

- Derivar del histograma de listas reales el subconjunto de comandos, formatos
  de vértice y de textura antes de escribir el backend Vulkan.

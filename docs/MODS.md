# Mods (VFS)

Recomp de PES 6 PSP para Android ARM64. Los contenedores de bloques
(`0_text.afs`, `0_sound.afs`, `e_text.afs`...) se pueden modificar sin
reempaquetarlos: el HLE de IO pasa su lectura por el VFS (`profiles/pes6/host/vfs.cpp`).

## Formato de los .afs

Tabla de pares u32 LE `(bloque_inicio, n_bloques)` al principio, en bloques de
0x800 B; ocupa `tabla[0].bloque * 0x800` bytes y termina en el primer par
`(0,0)`. `0_text.afs`: 11.922 entradas; `e_text.afs`: 396; `0_sound.afs`: 542.

## Estructura de un mod

Carpeta `mods/` junto a `assets/` (en Android, `filesDir/mods`; en pruebas,
`$PES6_MODS`):

```
mods/<mod>/afs/<contenedor>/<indice>.<ext>
mods/0_mis_caras/afs/0_text/00123.bin     # sustituye la entrada 123 de 0_text.afs
```

- El indice es decimal; la extension es libre y el tamano tambien (puede ser
  mayor o menor que el original).
- Orden: alfabetico por nombre de mod, el ultimo gana. Se ignoran carpetas que
  empiecen por `.` o `_` y las que contengan un fichero `disabled`.
- `over.afs` no admite mods (el AOT de overlays corresponde a los reales).

## Como funciona

El juego ve un fichero virtual: tabla parcheada + contenido original + entradas
nuevas al final (alineadas a 0x800). Las entradas sin mod se leen del fichero
original sin copiarse. Si ningun mod afecta al fichero, se abre el original.

## Herramientas

```sh
tools/afs_bloques.py 0_text.afs --listar
tools/afs_bloques.py 0_text.afs --extraer 123 -o 00123.bin
tools/afs_bloques.py 0_text.afs --extraer-todo build/0_text

g++ -std=c++20 -I profiles/pes6/host tools/vfs_test.cpp profiles/pes6/host/vfs.cpp -o /tmp/vfs_test
/tmp/vfs_test assets/e_text.afs      # pruebas contra un .afs real
```

## Limites conocidos

- Si el juego guarda tamanos de entrada fuera de la tabla (por ejemplo dentro
  del propio contenido o del EBOOT), una entrada de otro tamano puede necesitar
  que el contenido tambien lo indique.
- Los formatos internos de las entradas (modelos, texturas, animaciones) no se
  documentan aqui todavia.

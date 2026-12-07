// VFS de mods para los contenedores de bloques de PES 6 (0_text.afs,
// 0_sound.afs, e_text.afs...).
//
// Los .afs de PES 6 PSP empiezan con una tabla de pares u32 (bloque_inicio,
// n_bloques) en unidades de 0x800 B; la tabla ocupa `tabla[0].bloque * 0x800`
// bytes y termina en el primer par (0,0). El juego lee esa tabla y despues
// salta a cada entrada. Para sustituir entradas sin reempaquetar, el VFS
// presenta al juego un fichero virtual: la tabla parcheada + el contenido
// original + las entradas nuevas anadidas al final (alineadas a 0x800).
//
// Estructura de un mod (carpeta junto a assets/, p. ej. filesDir/mods):
//   mods/<mod>/afs/<contenedor>/<indice>.<ext>
//   mods/0_mi_mod/afs/0_text/00123.bin   -> sustituye la entrada 123 de 0_text.afs
// - <indice> es decimal; la extension es libre.
// - Los mods se aplican por orden alfabetico del nombre; el ultimo gana.
// - Se ignoran carpetas que empiecen por '.' o '_' y las que contengan un
//   fichero llamado `disabled`.
// - over.afs no admite mods (su AOT esta compilado para los overlays reales).
//
// A diferencia de la primera version, NO usa `fopencookie` (glibc): bionic no
// lo tiene. El HLE de IO consulta esta clase directamente para read/seek, asi
// que el mismo codigo compila en Termux, CI y el APK.
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

namespace psprecomp {

class VfsFile {
public:
    VfsFile();
    ~VfsFile();
    VfsFile(const VfsFile &) = delete;
    VfsFile &operator=(const VfsFile &) = delete;

    // Lee hasta `len` bytes desde la posicion actual. -1 en error.
    std::int64_t read(void *dst, std::size_t len);
    // Mueve la posicion (SEEK_SET/CUR/END). Devuelve la nueva o -1.
    std::int64_t seek(std::int64_t offset, int whence);
    std::uint64_t tell() const;
    std::uint64_t size() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    friend std::shared_ptr<VfsFile> vfs_open_with_root(
        const std::string &host_path, const std::string &mods_root,
        std::size_t *replaced);
};

// Raiz de mods: $PES6_MODS o "mods".
std::string vfs_mods_root();

// Abre `host_path` en solo lectura aplicando los mods que correspondan.
// Devuelve nullptr si no hay mods aplicables o no se puede abrir el fichero
// base; en ese caso el llamante debe usar fopen normal.
std::shared_ptr<VfsFile> vfs_open_readonly(const std::string &host_path);

// Para pruebas: abre con una raiz de mods concreta y devuelve cuantas entradas
// se sustituyeron (0 = sin VFS).
std::shared_ptr<VfsFile> vfs_open_with_root(const std::string &host_path,
                                            const std::string &mods_root,
                                            std::size_t *replaced);

}  // namespace psprecomp

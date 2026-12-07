// Prueba del cargador: carga el ELF en la RAM guest y verifica el mapa.
// Uso: loader_test EBOOT.ELF [funciones.json]
#include <cstdio>

#include "loader/image.hpp"

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "uso: %s EBOOT.ELF [funciones.json]\n", argv[0]);
        return 2;
    }
    pes6::GuestImage img;
    std::string err;
    if (!img.load_elf(argv[1], &err)) {
        std::fprintf(stderr, "error: %s\n", err.c_str());
        return 1;
    }
    std::printf("entry 0x%08X\n", img.entry());
    for (const auto& s : img.segments()) {
        std::printf("seg 0x%08X filesz %u memsz %u flags 0x%X\n",
                    s.vaddr, s.filesz, s.memsz, s.flags);
    }
    std::printf("primeras instrucciones en entry:\n");
    for (int i = 0; i < 6; ++i) {
        std::printf("  0x%08X  %08X\n", img.entry() + i * 4,
                    img.read<uint32_t>(img.entry() + i * 4));
    }
    return 0;
}

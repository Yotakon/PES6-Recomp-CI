// Bootstrap mínimo del perfil PES 6: carga el ELF descifrado en la RAM guest,
// registra el corpus AOT generado y (opcional) ejecuta la entry.
//
//   pes6_native [EBOOT.ELF] [--run N]
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>

#include "psprecomp/elf32.hpp"
#include "psprecomp/runtime.hpp"

namespace psprecomp {
void register_generated_functions(Runtime &runtime);
}

int main(int argc, char **argv) {
    const char *elf_path = "assets/pes6_EBOOT.ELF";
    std::uint64_t dispatches = 0;

    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--run") == 0) {
            dispatches = (i + 1 < argc) ? std::strtoull(argv[++i], nullptr, 0) : 100000u;
        } else if (argv[i][0] != '-') {
            elf_path = argv[i];
        }
    }

    try {
        psprecomp::Runtime runtime;
        auto elf = psprecomp::Elf32Image::from_file(elf_path);
        const auto relocs = elf.load_and_relocate(runtime.memory());
        const auto module = elf.find_module_info(runtime.memory());
        std::size_t imports = 0;
        if (module) imports = elf.scan_imports(runtime.memory(), *module).size();

        psprecomp::register_generated_functions(runtime);
        const auto entry = elf.runtime_entry();
        std::printf("entry 0x%08X  funciones %zu  imports %zu  relocs %u\n",
                    entry, runtime.function_count(), imports, relocs.total);

        if (dispatches) {
            runtime.run(entry, dispatches);
            std::printf("parada: %s\n", runtime.stop_reason().c_str());
        }
    } catch (const std::exception &e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
    return 0;
}

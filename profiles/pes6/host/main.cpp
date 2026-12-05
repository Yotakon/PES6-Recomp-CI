// Bootstrap mínimo del perfil PES 6: carga el ELF descifrado en la RAM guest,
// registra el corpus AOT y ejecuta la entry con un stack y gp válidos.
//
//   pes6_native [EBOOT.ELF] [--run N] [--trace M]
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>

#include "psprecomp/allegrex_context.hpp"
#include "psprecomp/elf32.hpp"
#include "psprecomp/runtime.hpp"

namespace psprecomp {
void register_generated_functions(Runtime &runtime);
void register_pes6_hle(Runtime &runtime);
void register_pes6_resume(Runtime &runtime);
void pes6_install_core_hle(Runtime &runtime);
}

int main(int argc, char **argv) {
    const char *elf_path = "assets/pes6_EBOOT.ELF";
    std::uint64_t dispatches = 0;
    std::uint64_t trace = 0;

    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--run") == 0 && i + 1 < argc) {
            dispatches = std::strtoull(argv[++i], nullptr, 0);
        } else if (std::strcmp(argv[i], "--trace") == 0 && i + 1 < argc) {
            trace = std::strtoull(argv[++i], nullptr, 0);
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
        psprecomp::register_pes6_hle(runtime);
        psprecomp::register_pes6_resume(runtime);
        psprecomp::pes6_install_core_hle(runtime);
        const auto entry = elf.runtime_entry();
        std::printf("entry 0x%08X  funciones %zu  imports %zu  relocs %u\n",
                    entry, runtime.function_count(), imports, relocs.total);

        if (!dispatches) return 0;

        static std::uint32_t gp = module ? module->gp : 0u;
        static bool initialised = false;
        psprecomp::set_runtime_pre_dispatch_hook(
            [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx,
               std::uint32_t, std::int32_t) {
                if (initialised) return;
                ctx.gpr[28] = gp;         // gp del modulo
                ctx.gpr[29] = 0x09F00000u;  // stack del hilo principal
                ctx.gpr[31] = 0u;
                initialised = true;
            });

        runtime.run(entry, dispatches);
        std::printf("parada: %s\n", runtime.stop_reason().c_str());
    } catch (const std::exception &e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
    return 0;
}

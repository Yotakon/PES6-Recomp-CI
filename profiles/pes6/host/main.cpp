// Bootstrap mínimo del perfil PES 6: carga el ELF descifrado en la RAM guest,
// registra el corpus AOT generado y (opcional) ejecuta el entry.
//
//   pes6_native [EBOOT.ELF] [--run N] [--entry] [--sp HEX]
//
// --run usa el bucle de despacho del runtime (aún sin contexto inicial: el
// entry necesita sp/gp y HLE). --entry ejecuta el entry una vez con un contexto
// mínimo (sp, gp del módulo, a0/a1=0) para depurar hasta la primera import.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>

#include "psprecomp/elf32.hpp"
#include "psprecomp/runtime.hpp"

namespace psprecomp {
void register_generated_functions(Runtime &runtime);
}

namespace {
std::uint32_t g_entry_pc = 0;
std::uint32_t g_entry_sp = 0;
std::uint32_t g_entry_gp = 0;

// El dispatcher solo fija pc. Este trampolin, registrado en una direccion
// libre, da el contexto inicial (sp/gp/ra/a0/a1) y salta al entry real.
void entry_trampoline(psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) {
    ctx.gpr[29] = g_entry_sp;
    ctx.gpr[28] = g_entry_gp;
    ctx.gpr[31] = 0;
    ctx.gpr[4] = 0;  // argc
    ctx.gpr[5] = 0;  // argv
    ctx.pc = g_entry_pc;
}
}  // namespace

int main(int argc, char **argv) {
    const char *elf_path = "assets/pes6_EBOOT.ELF";
    std::uint64_t dispatches = 0;
    bool probe_entry = false;
    std::uint32_t initial_sp = 0x09FFF000u;

    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--run") == 0) {
            dispatches = (i + 1 < argc) ? std::strtoull(argv[++i], nullptr, 0) : 100000u;
        } else if (std::strcmp(argv[i], "--entry") == 0) {
            probe_entry = true;
        } else if (std::strcmp(argv[i], "--sp") == 0 && i + 1 < argc) {
            initial_sp = static_cast<std::uint32_t>(std::strtoul(argv[++i], nullptr, 0));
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
        if (module) {
            std::printf("modulo %s  gp 0x%08X  stubs 0x%08X-0x%08X\n",
                        module->name.c_str(), module->gp, module->stub_top,
                        module->stub_end);
        }

        if (probe_entry) {
            constexpr std::uint32_t kTrampoline = 0x08999140u;  // hueco entre .sceStub y .lib.stub
            g_entry_pc = entry;
            g_entry_sp = initial_sp;
            g_entry_gp = module ? module->gp : 0;
            runtime.register_function(kTrampoline, &entry_trampoline, "entry_trampoline");
            runtime.run(kTrampoline, dispatches ? dispatches : 100000u);
            std::printf("parada: %s  pc 0x%08X  sp configurado 0x%08X\n",
                        runtime.stop_reason().c_str(), psprecomp::runtime_dispatch_pc(),
                        initial_sp);
        } else if (dispatches) {
            runtime.run(entry, dispatches);
            std::printf("parada: %s\n", runtime.stop_reason().c_str());
        }
    } catch (const std::exception &e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
    return 0;
}

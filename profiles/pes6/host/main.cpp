// Bootstrap del perfil PES 6: carga el ELF, registra el AOT y ejecuta la entry
// con contexto inicial (sp/gp/ra). Los hilos que el juego crea se ejecutan
// secuencialmente con su propio stack.
//
//   pes6_native [EBOOT.ELF] [--run N]     (PES6_TRACE=N traza despachos)
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <map>

#include "psprecomp/allegrex_context.hpp"
#include "psprecomp/elf32.hpp"
#include "psprecomp/runtime.hpp"

namespace psprecomp {
void register_generated_functions(Runtime &runtime);
void register_pes6_hle(Runtime &runtime);
void register_pes6_resume(Runtime &runtime);
void pes6_install_core_hle(Runtime &runtime);
void pes6_install_audio_hle(Runtime &runtime);
void pes6_install_ge(Runtime &runtime);
void pes6_register_leaf_returns(Runtime &runtime);
bool pes6_take_pending_thread(std::uint32_t *entry, std::uint32_t *arglen,
                              std::uint32_t *argp);
std::size_t pes6_dropped_threads();
}  // namespace psprecomp

namespace {

// Mapa de RAM del guest (32 MB): imagen 0x08804000-0x09C0C000, heap HLE
// 0x09C10000-0x09F00000, stacks de hilos y k0/k1 en 0x09F00000-0x0A000000.
// Ver hle_core.cpp.
constexpr std::uint32_t kMainSp = 0x09FFFFC0u;
constexpr std::uint32_t kThreadSpTop = 0x09FF0000u;
constexpr std::uint32_t kThreadSpStride = 0x20000u;  // 128 KB por hilo
constexpr std::uint32_t kThreadSpFloor = 0x09F00000u;
constexpr std::uint32_t kK0 = 0x09FFF000u;
constexpr std::uint32_t kK1 = 0x09FFF400u;
constexpr int kThreadRuns = 8;

struct RunInit {
    bool pending = false;
    std::uint32_t sp = 0;
    std::uint32_t a0 = 0;
    std::uint32_t a1 = 0;
};

RunInit g_init;
std::uint32_t g_gp = 0;
std::uint32_t g_last_pc = 0;
std::FILE *g_misses = nullptr;
bool g_skip_misses = true;
std::uint64_t g_trace_left = 0;

void init_hook(psprecomp::Runtime &, psprecomp::AllegrexContext &ctx,
               std::uint32_t pc, std::int32_t) {
    g_last_pc = pc;
    if (g_trace_left) {
        --g_trace_left;
        std::fprintf(stderr, "[trace] pc=0x%08X ra=0x%08X sp=0x%08X\n", pc,
                     ctx.gpr[31], ctx.gpr[29]);
    }
    if (!g_init.pending) return;
    g_init.pending = false;
    ctx.gpr[28] = g_gp;
    ctx.gpr[29] = g_init.sp;
    ctx.gpr[4] = g_init.a0;
    ctx.gpr[5] = g_init.a1;
    ctx.gpr[31] = 0u;
    // k0/k1: el codigo de Sony los usa como punteros de trabajo tras un syscall.
    // Van en el tramo alto de la RAM, fuera de heap y stacks.
    ctx.gpr[26] = kK0;
    ctx.gpr[27] = kK1;
}

// Despacho sin funcion: se anota y, si el modo skip esta activo, se emula el
// retorno a $ra para seguir ejecutando y recoger mas fallos en la misma pasada.
std::map<std::uint32_t, unsigned> g_miss_count;
constexpr unsigned kMaxMissPerPc = 4;

bool miss_hook(psprecomp::Runtime &, psprecomp::AllegrexContext &ctx,
               std::uint32_t pc) {
    if (g_misses != nullptr) {
        std::fprintf(g_misses, "0x%08X,0x%08X,0x%08X,0x%08X\n", pc, g_last_pc,
                     ctx.gpr[31], ctx.gpr[29]);
    }
    if (!g_skip_misses) return false;
    if (++g_miss_count[pc] > kMaxMissPerPc) return false;
    if (ctx.gpr[31] == 0u || ctx.gpr[31] == pc) return false;
    ctx.pc = ctx.gpr[31];
    return true;
}

}  // namespace

int main(int argc, char **argv) {
    const char *elf_path = "assets/pes6_EBOOT.ELF";
    std::uint64_t dispatches = 0;

    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--run") == 0 && i + 1 < argc) {
            dispatches = std::strtoull(argv[++i], nullptr, 0);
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
        psprecomp::pes6_install_audio_hle(runtime);
        psprecomp::pes6_install_ge(runtime);
        psprecomp::pes6_register_leaf_returns(runtime);

        const auto entry = elf.runtime_entry();
        std::printf("entry 0x%08X  funciones %zu  imports %zu  relocs %u\n",
                    entry, runtime.function_count(), imports, relocs.total);
        if (!dispatches) return 0;

        g_gp = module ? module->gp : 0u;
        if (const char *trace = std::getenv("PES6_TRACE")) {
            g_trace_left = std::strtoull(trace, nullptr, 0);
        }
        psprecomp::set_runtime_pre_dispatch_hook(init_hook);

        if (const char *miss_path = std::getenv("PES6_MISSES")) {
            g_misses = std::fopen(miss_path, "w");
            if (g_misses != nullptr) {
                std::fprintf(g_misses, "pc,last,ra,sp\n");
                std::fprintf(stderr, "[miss] registro en %s (skip=%d)\n", miss_path,
                             g_skip_misses ? 1 : 0);
            }
        }
        if (std::getenv("PES6_NO_SKIP") != nullptr) g_skip_misses = false;
        psprecomp::set_runtime_miss_hook(miss_hook);

        const auto run_one = [&](std::uint32_t pc, std::uint32_t sp,
                                 std::uint32_t a0, std::uint32_t a1,
                                 const char *tag) {
            g_init = {true, sp, a0, a1};
            runtime.run(pc, dispatches);
            std::printf("[%s] pc=0x%08X parada: %s\n", tag, pc,
                        runtime.stop_reason().c_str());
        };

        run_one(entry, kMainSp, 0u, 0u, "main");

        std::uint32_t te = 0, tl = 0, tp = 0;
        int threads = 0;
        while (threads < kThreadRuns && psprecomp::pes6_take_pending_thread(&te, &tl, &tp)) {
            const std::uint32_t sp = kThreadSpTop - kThreadSpStride * static_cast<std::uint32_t>(threads);
            if (sp <= kThreadSpFloor) {
                std::printf("sin stack para el hilo entry=0x%08X\n", te);
                break;
            }
            std::printf("hilo pendiente entry=0x%08X arglen=%u argp=0x%08X sp=0x%08X\n",
                        te, tl, tp, sp);
            run_one(te, sp, tl, tp, "thread");
            ++threads;
        }
        const auto dropped = psprecomp::pes6_dropped_threads();
        if (dropped) std::printf("hilos descartados por cola llena: %zu\n", dropped);
    } catch (const std::exception &e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
    return 0;
}

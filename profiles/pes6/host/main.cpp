// Bootstrap del perfil PES 6: carga el ELF, registra el AOT y ejecuta la entry
// con contexto inicial (sp/gp/ra). Los hilos que el juego crea se ejecutan
// secuencialmente con su propio stack.
//
//   pes6_native [EBOOT.ELF] [--run N] [--probar 0xADDR]
//                (PES6_TRACE=N traza despachos)
//   --probar entra en un bloque AOT suelto con un stack sintetico (humo para
//   destinos de tabla de salto).
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <chrono>
#include <map>
#include <vector>
#include <thread>

#include "psprecomp/allegrex_context.hpp"
#include "psprecomp/elf32.hpp"
#include "psprecomp/runtime.hpp"
#include <string_view>

namespace psprecomp {
using RuntimePreImportHook = void (*)(Runtime &, AllegrexContext &, std::string_view,
                                      std::uint32_t);
void set_runtime_pre_import_hook(RuntimePreImportHook hook) noexcept;
}  // namespace psprecomp
#include "audio_device.hpp"
#include "input.hpp"
#include "hle_ram.hpp"

#ifdef PES6_HAVE_VULKAN
#include "ge/ge_present.hpp"
#endif

namespace psprecomp {
void register_generated_functions(Runtime &runtime);
void register_pes6_hle(Runtime &runtime);
void register_pes6_resume(Runtime &runtime);
void pes6_install_core_hle(Runtime &runtime);
void pes6_install_audio_hle(Runtime &runtime);
void pes6_install_ge(Runtime &runtime);
void pes6_hook_overlay_mount(Runtime &runtime, AllegrexContext &ctx,
                             std::uint32_t pc);
bool pes6_overlay_selftest(Runtime &runtime);
bool pes6_overlay_loader_probe(Runtime &runtime, std::uint32_t gp);
void pes6_register_leaf_returns(Runtime &runtime);
bool pes6_take_pending_thread(std::uint32_t *uid, std::uint32_t *entry,
                              std::uint32_t *arglen, std::uint32_t *argp);
void pes6_last_thread_pila(std::uint32_t *pila, const char **nombre);
bool pes6_pending_thread_pila(std::uint32_t *pila, const char **nombre);
const std::uint8_t *pes6_last_thread_args(std::uint32_t *len);
std::uint64_t pes6_now_us();
bool pes6_alarms_idle(Runtime &rt, std::uint64_t *next_due);
void pes6_vblank_tick(Runtime &rt);
std::uint64_t pes6_time_scale();
bool pes6_take_frame_pending();
bool pes6_take_block(std::uint32_t *uid, std::uint32_t *sema, bool *is_delay,
                     std::uint64_t *wake_us);
bool pes6_take_woken(std::uint32_t *uid);
std::uint32_t pes6_thread_prio(std::uint32_t uid);
void pes6_thread_ended(std::uint32_t uid);
bool pes6_thread_deleted(std::uint32_t uid);
std::size_t pes6_dropped_threads();
}  // namespace psprecomp

static bool g_anillo_activo = false;
static int g_anillo_uid = 4100;
static std::uint32_t g_anillo[4096];
static std::uint64_t g_anillo_n = 0;
namespace {

// Mapa de RAM del guest (32 MB): imagen 0x08804000-0x09C0C000, heap HLE
// 0x09C10000-0x09F00000, stacks de hilos y k0/k1 en 0x09F00000-0x0A000000.
// Ver hle_core.cpp.
constexpr std::uint32_t kMainSp = 0x09FFFFC0u;
constexpr std::uint32_t kK0 = 0x09FFF000u;
constexpr std::uint32_t kK1 = 0x09FFF400u;

struct RunInit {
    bool pending = false;
    std::uint32_t sp = 0;
    std::uint32_t a0 = 0;
    std::uint32_t a1 = 0;
};

#ifdef PES6_HAVE_VULKAN
pes6::ge::Presenter g_presenter;
psprecomp::Runtime *g_present_runtime = nullptr;
std::uint64_t g_present_next = 0;

// Presenta el framebuffer del guest. Solo hace algo si el juego llamo a
// sceDisplaySetFrameBuf (stride != 0). La direccion se canonicaliza y se elige
// la region correcta (RAM 0x08.. o VRAM 0x04..).
void present_once(psprecomp::Runtime &rt) {
    std::uint32_t address = 0, stride = 0, format = 0;
    pes6::ge::pes6_ge_get_framebuffer(address, stride, format);
    if (std::getenv("PES6_PRESENT_STATS")) {
        std::fprintf(stderr, "[present-tick] addr=0x%08X stride=%u fmt=%u\n",
                     address, stride, format);
    }
    if (stride == 0) return;
    const std::uint32_t canon = address & 0x1FFFFFFFu;
    const std::uint8_t *base = nullptr;
    std::size_t size = 0, offset = 0;
    if (canon >= 0x08000000u && canon < 0x0A000000u) {
        const auto &ram = rt.memory().bytes();
        base = ram.data();
        size = ram.size();
        offset = canon - 0x08000000u;
    } else if (canon >= 0x04000000u && canon < 0x04400000u) {
        const auto &vram = rt.memory().vram_bytes();
        base = vram.data();
        size = vram.size();
        offset = canon - 0x04000000u;
    }
    if (base == nullptr) return;
    g_presenter.set_framebuffer(static_cast<std::uint32_t>(offset), stride, format);
    const bool ok = g_presenter.present(base, size);
    if (std::getenv("PES6_PRESENT_STATS")) {
        std::fprintf(stderr, "[present] addr=0x%08X canon=0x%08X stride=%u fmt=%u ok=%d\n",
                     address, canon, stride, format, ok ? 1 : 0);
    }
    if (const char *out = std::getenv("PES6_FRAME_OUT")) {
        g_presenter.save_ppm(out);
    }
}
#endif

RunInit g_init;
std::uint32_t g_gp = 0;
std::uint32_t g_last_pc = 0;
std::FILE *g_misses = nullptr;
bool g_skip_misses = true;
std::uint64_t g_trace_left = 0;
bool g_loader_probe_pending = false;
bool g_loader_probe_done = false;

void init_hook(psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx,
               std::uint32_t pc, std::int32_t) {
    g_last_pc = pc;
    // Prueba del cargador guest: espera a que el gestor de modulos del juego
    // haya inicializado su tabla y ejecuta una copia real desde un buffer.
    if (g_loader_probe_pending && !g_loader_probe_done &&
        rt.memory().load32(0x08A07DFCu) != 0u &&
        rt.memory().load32(0x08A07E00u) != 0u) {
        g_loader_probe_done = true;
        (void)psprecomp::pes6_overlay_loader_probe(rt, g_gp);
        rt.stop("ovl-loader-probe");
        return;
    }
    if (g_anillo_activo && pc == 0x08819928u) {
        if (FILE *fr = std::fopen("/tmp/ram_out.bin", "wb")) {
            std::fwrite(rt.memory().raw_pointer(0x08000000u, 0x02000000u), 1, 0x02000000u, fr);
            std::fclose(fr);
        }
    }
    if (g_anillo_activo && (pc == 0x08819910u || pc == 0x08819928u || pc == 0x08808D40u || pc == 0x08808720u ||
                            pc == 0x088092ECu || pc == 0x08819748u))
        std::fprintf(stderr, "[ring-pc] %08X v0=%08X a0=%08X a1=%08X a2=%08X a3=%08X\n", pc,
                     ctx.gpr[2], ctx.gpr[4], ctx.gpr[5], ctx.gpr[6], ctx.gpr[7]);
    if (g_anillo_activo && pc == 0x08808D40u) {
        const std::uint32_t st = ctx.gpr[4];
        const std::uint32_t nin = rt.memory().load32(st);
        std::fprintf(stderr, "[inflate] strm=%08X next_in=%08X avail_in=%u next_out=%08X avail_out=%u data:",
                     st, nin, rt.memory().load32(st + 4), rt.memory().load32(st + 12), rt.memory().load32(st + 16));
        for (std::uint32_t o = 0; o < 24u; ++o) std::fprintf(stderr, " %02X", rt.memory().load8(nin + o));
        std::fprintf(stderr, "\n");
        if (FILE *fr = std::fopen("/tmp/ram_in.bin", "wb")) {
            std::fwrite(rt.memory().raw_pointer(0x08000000u, 0x02000000u), 1, 0x02000000u, fr);
            std::fclose(fr);
        }
        if (FILE *fg = std::fopen("/tmp/regs_in.txt", "w")) {
            for (int i = 0; i < 32; ++i) std::fprintf(fg, "%u\n", ctx.gpr[i]);
            std::fprintf(fg, "%u\n%u\n", ctx.hi, ctx.lo);
            std::fclose(fg);
        }
        if (FILE *fo = std::fopen("/tmp/inflate_in.bin", "wb")) {
            for (std::uint32_t o = 0; o < rt.memory().load32(st + 4); ++o)
                std::fputc(rt.memory().load8(nin + o), fo);
            std::fclose(fo);
        }
    }
    if (g_anillo_activo) {
        const auto uid = psprecomp::runtime_thread_uid();
        if (uid == g_anillo_uid) g_anillo[g_anillo_n++ % 4096u] = pc;
    }
    if (pc == 0x08825790u && std::getenv("PES6_STATE_LOG")) {
        std::fprintf(stderr,
                     "[state] 0x%08X 60A0=%02X 60A1=%02X counter=%u\n",
                     rt.memory().load32(0x089ECF88u), rt.memory().load8(0x089D60A0u),
                     rt.memory().load8(0x089D60A1u), rt.memory().load32(0x089D6070u));
    }
    pes6_hook_overlay_mount(rt, ctx, pc);
#ifdef PES6_HAVE_VULKAN
    if (g_present_runtime != nullptr) {
        ++g_present_next;
        if (g_present_next >= 250000u) {
            g_present_next = 0;
            present_once(rt);
        }
    }
#endif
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
// PES6_MAX_MISS permite recolectar muchos PC sin traducir en una sola pasada
// (se emula el retorno a $ra); util para sembrar en lote antes de regenerar.
const unsigned kMaxMissPerPc = [] {
    const char *t = std::getenv("PES6_MAX_MISS");
    const auto v = t != nullptr ? std::strtoul(t, nullptr, 0) : 0ul;
    return static_cast<unsigned>(v != 0ul ? v : 4ul);
}();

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

namespace {
void traza_nativa(psprecomp::Runtime &, psprecomp::AllegrexContext &c, std::string_view lib,
                  std::uint32_t nid) {
    static std::uint64_t n = 0;
    ++n;
    std::fprintf(stderr, "[hlecall] #%llu hilo=%d %.*s::%08X a0=%08X a1=%08X a2=%08X ra=%08X\n",
                 static_cast<unsigned long long>(n), psprecomp::runtime_thread_uid(),
                 static_cast<int>(lib.size()), lib.data(), nid, c.gpr[4], c.gpr[5], c.gpr[6],
                 c.gpr[31]);
}
}  // namespace
static void kt_dump(psprecomp::Runtime &runtime) {
    auto &m = runtime.memory();
    for (std::uint32_t a = 0x089F5E00u; a < 0x089F5E80u; a += 16u)
        std::fprintf(stderr, "[kt] %08X: %08X %08X %08X %08X\n", a, m.load32(a), m.load32(a + 4u),
                     m.load32(a + 8u), m.load32(a + 12u));
    for (std::uint32_t q = 0u; q <= 3u; ++q) {
        std::uint32_t req = m.load32(0x089F5E00u + q * 8u);
        for (int n = 0; n < 3 && req != 0u && req < 0x0A000000u; ++n) {
            std::fprintf(stderr, "[kt] cola%u req%d @%08X:", q, n, req);
            for (std::uint32_t o = 0; o < 0x90u; o += 4u) {
                if (o % 32u == 0u) std::fprintf(stderr, "\n[kt]   +%02X:", o);
                std::fprintf(stderr, " %08X", m.load32(req + o));
            }
            std::fprintf(stderr, "\n");
            req = m.load32(req);
        }
    }
}
int main(int argc, char **argv) {
    psprecomp::GuestMemory::tolerate_invalid = true;
    const char *elf_path = "assets/pes6_EBOOT.ELF";
    std::uint64_t dispatches = 0;
    std::uint32_t probar = 0;

    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--run") == 0 && i + 1 < argc) {
            dispatches = std::strtoull(argv[++i], nullptr, 0);
        } else if (std::strcmp(argv[i], "--probar") == 0 && i + 1 < argc) {
            probar = static_cast<std::uint32_t>(std::strtoul(argv[++i], nullptr, 0));
        } else if (argv[i][0] != '-') {
            elf_path = argv[i];
        }
    }

    try {
        g_loader_probe_pending = std::getenv("PES6_OVL_LOADER_PROBE") != nullptr;
        if (const char *r = std::getenv("PES6_RING")) { g_anillo_activo = true; g_anillo_uid = std::atoi(r); }
        if (std::getenv("PES6_HLE_TRACE")) psprecomp::set_runtime_pre_import_hook(traza_nativa);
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
        // sceCtrl lee el estado atomico de input.cpp (guion PES6_PAD incluido).
        psprecomp::pes6_install_input(runtime);
        psprecomp::pes6_install_audio_hle(runtime);
        psprecomp::pes6_install_ge(runtime);
        psprecomp::pes6_register_leaf_returns(runtime);

        const auto entry = elf.runtime_entry();
        std::printf("entry 0x%08X  funciones %zu  imports %zu  relocs %u\n",
                    entry, runtime.function_count(), imports, relocs.total);

        // Autotest del dispatcher por overlay con el over.afs y el AOT reales.
        // No arranca el juego; se usa cuando el guion no llega a montar un
        // modulo. PES6_OVL_SELFTEST=1 -> select+defaultdataset (misma ventana).
        if (std::getenv("PES6_OVL_SELFTEST") != nullptr) {
            const bool ok = psprecomp::pes6_overlay_selftest(runtime);
            std::printf("selftest overlays: %s\n", ok ? "OK" : "FALLO");
            return ok ? 0 : 1;
        }

        if (!dispatches && !probar) return 0;

        g_gp = module ? module->gp : 0u;

#ifdef PES6_HAVE_VULKAN
        if (std::getenv("PES6_PRESENT") != nullptr) {
            // La PSP muestra siempre 480x272; el buffer puede tener stride 512
            // (video y menus), asi que se leen 480 columnas con ese stride.
            if (g_presenter.init(480, 272)) {
                g_present_runtime = &runtime;
                std::fprintf(stderr, "[ge] present 480x272 swapchain=%s\n",
                             g_presenter.has_swapchain() ? "si" : "no");
            } else {
                std::fprintf(stderr, "[ge] backend Vulkan no disponible\n");
            }
        }
#endif

        // Prueba de humo de un bloque AOT suelto (p.ej. un destino de tabla):
        // se entra en `probar` con un stack sintetico cuyo $ra guardado es
        // 0xDEADBEE0; si el bloque se ejecuta, la parada es ese centinela.
        if (probar) {
            psprecomp::AllegrexContext c{};
            c.pc = probar;
            c.gpr[28] = g_gp;
            c.gpr[29] = 0x09E80000u;
            c.gpr[4] = 0u;
            c.gpr[5] = 0u;
            runtime.memory().store32(c.gpr[29], 0xDEADBEE0u);
            runtime.context() = c;
            runtime.run(probar, 2000);
            std::printf("probar 0x%08X -> pc=0x%08X parada: %s\n", probar,
                        runtime.context().pc, runtime.stop_reason().c_str());
            psprecomp::report_counted_pcs();
            return 0;
        }

        if (const char *trace = std::getenv("PES6_TRACE")) {
            g_trace_left = std::strtoull(trace, nullptr, 0);
        }
        psprecomp::set_runtime_pre_dispatch_hook(init_hook);
        // El dispatcher por overlay necesita ver el montaje aunque el gestor
        // del juego llame a 0x08879D74/0x0887A17C desde una cadena nativa, que
        // no pasa por el pre-despacho exterior. Se engancha siempre; el coste
        // es un switch de tres PCs por llamada encadenada. Para medir el
        // rendimiento sin el, PES6_NO_OVL_MOUNT_HOOK=1 (los overlays dejarian
        // de activarse y su AOT no se resolveria por id).
        if (std::getenv("PES6_NO_OVL_MOUNT_HOOK") == nullptr) {
            psprecomp::set_runtime_pre_chained_call_hook(
                [](psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx,
                   std::uint32_t target, std::uint32_t) {
                    psprecomp::pes6_hook_overlay_mount(rt, ctx, target);
                });
        }

        // La salida de audio se abre solo cuando se va a ejecutar el juego
        // (no en --probar ni en la consulta de informacion). Si falla, el HLE
        // sigue con PES6_AUDIO_DUMP o en silencio.
        struct AudioDeviceGuard {
            AudioDeviceGuard() { psprecomp::pes6_audio_open_device(); }
            ~AudioDeviceGuard() { psprecomp::pes6_audio_close_device(); }
        } audio_device;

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

        struct HostThread {
            std::uint32_t uid{};
            std::uint32_t entry{};
            psprecomp::AllegrexContext ctx{};
            bool ready{false};
            bool dead{false};
            bool blocked{false};
            bool is_delay{false};
            std::uint32_t sema{};
            std::uint64_t wake_us{};
            std::uint32_t pila_base{0};
            std::uint32_t pila_tam{0};
            bool pila_libre{false};
        };
        std::vector<HostThread> hilos;
        const auto nuevo_hilo = [&](std::uint32_t uid, std::uint32_t pc, std::uint32_t sp,
                                    std::uint32_t a0, std::uint32_t a1) {
            HostThread t;
            t.uid = uid;
            t.entry = pc;
            t.ready = true;
            t.ctx.pc = pc;
            t.ctx.gpr[28] = g_gp;
            t.ctx.gpr[29] = sp;
            t.ctx.gpr[4] = a0;
            t.ctx.gpr[5] = a1;
            t.ctx.gpr[26] = 0x09FFF000u;
            t.ctx.gpr[27] = 0x09FFF800u;
            hilos.push_back(t);
        };
        nuevo_hilo(1u, entry, kMainSp, 0u, 0u);
        psprecomp::pes6_ram_volcar(runtime, "arranque");

        // Entrada guionizada por despacho: PES6_PAD="D:MASK,D:MASK,..." con
        // D en despachos y MASK en hex (0x4000 = cruz). Sin guion, sin pulsar.
        struct PasoPad {
            std::uint64_t desde;
            std::uint32_t mask;
        };
        std::vector<PasoPad> pad;
        if (const char *guion = std::getenv("PES6_PAD")) {
            const char *p = guion;
            while (*p != '\0') {
                char *fin = nullptr;
                const std::uint64_t desde = std::strtoull(p, &fin, 0);
                if (fin == p || *fin != ':') break;
                const std::uint32_t mask = static_cast<std::uint32_t>(
                    std::strtoull(fin + 1, &fin, 0));
                pad.push_back({desde, mask});
                p = *fin == ',' ? fin + 1 : fin;
            }
            std::fprintf(stderr, "[pad] guion con %zu pasos\n", pad.size());
        }

        std::uint64_t ejecutados = 0;
        std::size_t siguiente = 0;
        while (ejecutados < dispatches && !hilos.empty()) {
#ifdef PES6_HAVE_VULKAN
            // El juego marca frame al llamar a sceDisplaySetFrameBuf; se
            // presenta aqui (fuera del slice) y no por conteo de despachos,
            // que el scheduler sobrecuenta.
            if (g_present_runtime != nullptr && psprecomp::pes6_take_frame_pending()) {
                present_once(runtime);
            }
#endif
            if (!pad.empty()) {
                std::uint32_t mask = 0;
                for (const auto &paso : pad) {
                    if (paso.desde <= ejecutados) mask = paso.mask;
                }
                pes6_set_buttons(mask);
            }
            // Reap de hilos muertos: antes se quedaban en el vector y el tope de
            // 8 acababa bloqueando la creacion de hilos nuevos del juego.
            for (auto &h : hilos) {
                if (h.dead && !h.pila_libre) {
                    psprecomp::pes6_ram_pila_liberar(h.uid);
                    h.pila_libre = true;
                }
            }
            if (std::count_if(hilos.begin(), hilos.end(),
                              [](const HostThread &h) { return h.dead; }) > 4) {
                hilos.erase(std::remove_if(hilos.begin(), hilos.end(),
                                           [](const HostThread &h) { return h.dead; }),
                            hilos.end());
                siguiente = 0;
            }
            std::uint32_t te = 0, tl = 0, tp = 0, tuid = 0;
            std::size_t vivos = static_cast<std::size_t>(std::count_if(
                hilos.begin(), hilos.end(), [](const HostThread &h) { return !h.dead; }));
            // Sin tope fijo de 8 hilos (los psmf del video son del 9 al 11) y
            // comprobando la pila antes de sacar el hilo de la cola.
            std::uint32_t pedida = 0;
            const char *nombre = "?";
            while (vivos < 24 &&
                   psprecomp::pes6_pending_thread_pila(&pedida, &nombre) &&
                   psprecomp::pes6_ram_pila_cabe(pedida) != 0u &&
                   psprecomp::pes6_take_pending_thread(&tuid, &te, &tl, &tp)) {
                std::uint32_t base_pila = 0, tam_pila = 0;
                if (!psprecomp::pes6_ram_pila_asignar(tuid, nombre, pedida,
                                                      &base_pila, &tam_pila)) {
                    std::fprintf(stderr,
                                 "[ram] sin pila para '%s' uid=%u (%u B)\n",
                                 nombre, tuid, pedida);
                    continue;
                }
                const std::uint32_t sp = base_pila + tam_pila - 16u;
                std::uint32_t alen = 0;
                const std::uint8_t *abytes = psprecomp::pes6_last_thread_args(&alen);
                std::uint32_t sp_ini = sp, a1 = tp;
                if (alen != 0u) {
                    sp_ini = sp - ((alen + 15u) & ~15u) - 16u;
                    for (std::uint32_t i = 0; i < alen; ++i)
                        runtime.memory().store8(sp_ini + 16u + i, abytes[i]);
                    a1 = sp_ini + 16u;
                }
                nuevo_hilo(tuid, te, sp_ini, tl, a1);
                hilos.back().pila_base = base_pila;
                hilos.back().pila_tam = tam_pila;
                ++vivos;
            }

            // Mapa de RAM cada N segundos si PES6_RAM=N (0: solo arranque).
            static std::uint64_t ultimo_ram = 0;
            static const std::uint64_t ram_cada = [] {
                const char *v = std::getenv("PES6_RAM");
                const auto n = v != nullptr ? std::strtoull(v, nullptr, 0) : 0ull;
                return static_cast<std::uint64_t>(n) * 1000000ull;
            }();
            if (ram_cada != 0u &&
                psprecomp::pes6_now_us() - ultimo_ram >= ram_cada) {
                ultimo_ram = psprecomp::pes6_now_us();
                psprecomp::pes6_ram_volcar(runtime, "periodico");
            }
            psprecomp::pes6_vblank_tick(runtime);
            std::uint32_t woken = 0;
            while (psprecomp::pes6_take_woken(&woken)) {
                for (auto &t : hilos) {
                    if (t.uid == woken) t.blocked = false;
                }
            }
            for (auto &t : hilos) {
                if (!t.dead && psprecomp::pes6_thread_deleted(t.uid)) t.dead = true;
            }
            const std::uint64_t now = psprecomp::pes6_now_us();
            for (auto &t : hilos) {
                if (t.blocked && t.is_delay && now >= t.wake_us) t.blocked = false;
            }

            int elegido = -1;
            std::uint32_t mejor_prio = UINT32_MAX;
            for (std::size_t i = 0; i < hilos.size(); ++i) {
                const std::size_t idx = (siguiente + i) % hilos.size();
                if (hilos[idx].ready && !hilos[idx].dead && !hilos[idx].blocked) {
                    const std::uint32_t pr = psprecomp::pes6_thread_prio(hilos[idx].uid);
                    if (elegido < 0 || pr < mejor_prio) {
                        elegido = static_cast<int>(idx);
                        mejor_prio = pr;
                    }
                }
            }
            if (elegido < 0) {
                // Todos bloqueados: si alguno espera por tiempo, dormir hasta
                // el primer vencimiento en vez de abandonar.
                std::uint64_t proximo = UINT64_MAX;
                for (const auto &t : hilos) {
                    if (t.blocked && t.is_delay && t.wake_us < proximo) proximo = t.wake_us;
                }
                std::uint64_t alarma = UINT64_MAX;
                if (psprecomp::pes6_alarms_idle(runtime, &alarma) && alarma < proximo)
                    proximo = alarma;
                if (proximo != UINT64_MAX) {
                    const std::uint64_t ahora = psprecomp::pes6_now_us();
                    if (proximo > ahora) {
                        std::this_thread::sleep_for(std::chrono::microseconds(
                            (proximo - ahora) / psprecomp::pes6_time_scale()));
                    }
                    continue;
                }
                std::printf("sin hilos listos (todos bloqueados)\n");
                for (const auto &t : hilos) {
                    std::printf("  hilo %u %s%s sema=%u wake=%llu\n", t.uid,
                                t.dead ? "muerto " : "",
                                t.blocked ? "bloqueado" : "listo",
                                t.sema, static_cast<unsigned long long>(t.wake_us));
                }
                break;
            }
            siguiente = static_cast<std::size_t>(elegido) + 1;
            auto &t = hilos[static_cast<std::size_t>(elegido)];

            if (const char *po = std::getenv("PES6_POISON"); po != nullptr) {
                static bool poisoned = false;
                if (!poisoned) {
                    poisoned = true;
                    const auto a = static_cast<std::uint32_t>(std::strtoul(po, nullptr, 0));
                    if (auto *m = const_cast<std::uint8_t *>(runtime.memory().raw_pointer(a, 0x2000u)))
                        std::memset(m, 0xAA, 0x2000u);
                }
            }
            runtime.context() = t.ctx;
            psprecomp::set_runtime_thread_identity(static_cast<std::int32_t>(t.uid), "host");
            // Tamano de slice configurable: slices grandes hacen que un hilo
            // pesado (audio) retrase a los demas decenas de segundos.
            static const std::uint64_t slice = [] {
                const char *t = std::getenv("PES6_SLICE_DISPATCH");
                const auto v = t != nullptr ? std::strtoull(t, nullptr, 0) : 0ull;
                return v != 0ull ? v : 50000ull;
            }();
            const std::uint64_t trozo = std::min<std::uint64_t>(slice, dispatches - ejecutados);
            const std::uint64_t t_slice = std::chrono::steady_clock::now().time_since_epoch().count();
            try {
                runtime.run(t.ctx.pc, trozo);
            } catch (...) {
                if (std::getenv("PES6_ADLER_TEST")) {
                    // Prueba aislada de adler32 (0x08808720) sobre datos conocidos.
                    for (std::uint32_t len : {1u, 5u, 16u, 100u, 3692u, 5553u}) {
                        for (std::uint32_t i = 0; i < len; ++i)
                            runtime.memory().store8(0x09D00000u + i, static_cast<std::uint8_t>(i * 7u + 3u));
                        psprecomp::AllegrexContext cx{};
                        cx.gpr[4] = 1u; cx.gpr[5] = 0x09D00000u; cx.gpr[6] = len;
                        cx.gpr[29] = 0x09F00000u; cx.gpr[28] = g_gp; cx.gpr[31] = 0u;
                        runtime.context() = cx;
                        runtime.run(0x08808720u, 2000000u);
                        std::uint32_t a = 1, b = 0;
                        for (std::uint32_t i = 0; i < len; ++i) {
                            a = (a + static_cast<std::uint8_t>(i * 7u + 3u)) % 65521u;
                            b = (b + a) % 65521u;
                        }
                        std::fprintf(stderr, "[adler] len=%u aot=%08X esperado=%08X pc=%08X\n", len,
                                     runtime.context().gpr[2], (b << 16) | a, runtime.context().pc);
                    }
                }
                if (g_anillo_activo) {
                    const std::uint64_t n = std::min<std::uint64_t>(g_anillo_n, 4096u);
                    std::fprintf(stderr, "[ring] ultimas %llu entradas:", (unsigned long long)n);
                    for (std::uint64_t k = g_anillo_n - n; k < g_anillo_n; ++k)
                        std::fprintf(stderr, " %08X", g_anillo[k % 4096u]);
                    std::fprintf(stderr, "\n");
                }
                if (std::getenv("PES6_KT_DUMP")) {
                    kt_dump(runtime);
                    std::fprintf(stderr, "[g] 1488=%08X 148C=%08X 187C=%08X 1880=%08X cf88=%08X cf90=%08X\n",
                                 runtime.memory().load32(0x08A81488u), runtime.memory().load32(0x08A8148Cu),
                                 runtime.memory().load32(0x08A8187Cu), runtime.memory().load32(0x08A81880u),
                                 runtime.memory().load32(0x089ECF88u), runtime.memory().load32(0x089ECF90u));
                }
                if (std::getenv("PES6_STACK_DUMP")) {
                    const auto sp = runtime.context().gpr[29];
                    for (std::uint32_t i = 0; i < 28u; ++i) {
                        const auto a = runtime.memory().load32(0x089D68B8u + i * 4u);
                        if (a) std::fprintf(stderr, "[arena] %u @%08X: %08X %08X\n", i, a,
                                            runtime.memory().load32(a), runtime.memory().load32(a + 4u));
                    }
                    for (std::uint32_t a = 0x08819740u; a < 0x088199C0u; a += 16u)
                        std::fprintf(stderr, "[obj] %08X: %08X %08X %08X %08X\n", a,
                                     runtime.memory().load32(a), runtime.memory().load32(a + 4u),
                                     runtime.memory().load32(a + 8u), runtime.memory().load32(a + 12u));
                    for (std::uint32_t a : {0x09C36100u, 0x09C160C0u, 0x08D17800u}) {
                        std::fprintf(stderr, "[buf] %08X:", a);
                        for (std::uint32_t o = 0; o < 32u; o += 4u)
                            std::fprintf(stderr, " %08X", runtime.memory().load32(a + o));
                        std::fprintf(stderr, "\n");
                    }
                    std::fprintf(stderr, "[stk] hilo %u sp=%08X:", t.uid, sp);
                    for (std::uint32_t o = 0; o < 0x600u; o += 4u) {
                        const std::uint32_t v = runtime.memory().load32(sp + o);
                        if (v >= 0x08804000u && v < 0x09000000u && (v & 3u) == 0u)
                            std::fprintf(stderr, " %08X", v);
                    }
                    std::fprintf(stderr, "\n");
                }
                throw;
            }
            t.ctx = runtime.context();
            if (std::getenv("PES6_SCHED_LOG")) {
                const auto us = (std::chrono::steady_clock::now().time_since_epoch().count() - t_slice) / 1000;
                std::fprintf(stderr, "[sched] hilo=%u ms=%lld stop=%s pc=0x%08X\n", t.uid,
                             static_cast<long long>(us / 1000), runtime.stop_reason().c_str(),
                             t.ctx.pc);
            }
            ejecutados += trozo;
            if (std::getenv("PES6_WATCH")) {
                static std::uint32_t w1 = 0xDEADBEEFu, w2 = 0xDEADBEEFu;
                const std::uint32_t n1 = runtime.memory().load32(0x08A81880u);
                const std::uint32_t n2 = runtime.memory().load32(0x08A8187Cu);
                if (n1 != w1 || n2 != w2) {
                    std::fprintf(stderr, "[watch] desp=%llu hilo=%u pc=%08X ra=%08X 1880=%08X 187C=%08X\n",
                                 static_cast<unsigned long long>(ejecutados), t.uid, t.ctx.pc,
                                 t.ctx.gpr[31], n1, n2);
                    w1 = n1; w2 = n2;
                }
            }

            if (const char *fm = std::getenv("PES6_FORCE_MENU")) {
                const std::uint64_t desde = std::strtoull(fm, nullptr, 0);
                if (ejecutados >= desde) {
                    runtime.memory().store8(0x089D60A1u, 1u);
                }
            }
            if (std::getenv("PES6_STATE_LOG") && ejecutados % 1000000ull == 0ull) {
                std::fprintf(stderr,
                             "[state] desp=%llu hilo=%u pc=0x%08X estado=0x%08X "
                             "60A0=%02X 60A1=%02X counter=%u\n",
                             static_cast<unsigned long long>(ejecutados), t.uid, t.ctx.pc,
                             runtime.memory().load32(0x089ECF88u),
                             runtime.memory().load8(0x089D60A0u),
                             runtime.memory().load8(0x089D60A1u),
                             runtime.memory().load32(0x089D6070u));
            }
            std::uint32_t buid = 0, bsema = 0;
            bool bdelay = false;
            std::uint64_t bwake = 0;
            if (psprecomp::pes6_take_block(&buid, &bsema, &bdelay, &bwake)) {
                t.blocked = true;
                t.is_delay = bdelay;
                t.sema = bsema;
                t.wake_us = bdelay ? bwake : 0;
            } else if (t.ctx.pc == 0) {
                t.dead = true;
                psprecomp::pes6_thread_ended(t.uid);
            } else if (runtime.stop_reason() != "yield" &&
                       runtime.stop_reason().rfind("Dispatch limit", 0) != 0) {
                std::printf("[hilo %u] parada: %s (pc=0x%08X)\n", t.uid,
                            runtime.stop_reason().c_str(), t.ctx.pc);
                break;
            }
        }
        if (std::getenv("PES6_STACK_DUMP")) {
            for (const auto &t : hilos) {
                if (t.dead) continue;
                std::printf("[stk] hilo %u sp=%08X:", t.uid, t.ctx.gpr[29]);
                int n = 0;
                for (std::uint32_t o = 0; o < 0x400u && n < 24; o += 4u) {
                    const std::uint32_t v = runtime.memory().load32(t.ctx.gpr[29] + o);
                    if (v >= 0x08804000u && v < 0x09000000u && (v & 3u) == 0u) {
                        std::printf(" %08X", v);
                        ++n;
                    }
                }
                std::printf("\n");
            }
        }
        if (const char *dp = std::getenv("PES6_DUMP_RAM")) {
            if (FILE *fr = std::fopen(dp, "wb")) {
                std::fwrite(runtime.memory().raw_pointer(0x08000000u, 0x02000000u), 1, 0x02000000u, fr);
                std::fclose(fr);
            }
        }
        if (const char *dp = std::getenv("PES6_DUMP_VRAM")) {
            const auto &vram = runtime.memory().vram_bytes();
            if (FILE *fr = std::fopen(dp, "wb")) {
                std::fwrite(vram.data(), 1, vram.size(), fr);
                std::fclose(fr);
            }
        }
        std::printf("scheduler: %llu despachos, %zu hilos\n",
                    static_cast<unsigned long long>(ejecutados), hilos.size());
        for (const auto &t : hilos) {
            std::printf("  hilo %u pc=0x%08X ra=0x%08X %s%s\n", t.uid, t.ctx.pc,
                        t.ctx.gpr[31], t.dead ? "muerto" : "vivo",
                        t.blocked ? " bloqueado" : "");
        }
        if (std::getenv("PES6_KT_DUMP")) {
            auto &m = runtime.memory();
            for (std::uint32_t a = 0x089F5E00u; a < 0x089F5E80u; a += 16u)
                std::printf("[kt] %08X: %08X %08X %08X %08X\n", a, m.load32(a), m.load32(a + 4u),
                            m.load32(a + 8u), m.load32(a + 12u));
            for (std::uint32_t q = 0u; q <= 3u; ++q) {
                std::uint32_t req = m.load32(0x089F5E00u + q * 8u);
                for (int n = 0; n < 3 && req != 0u && req < 0x0A000000u; ++n) {
                    std::printf("[kt] cola%u req%d @%08X:", q, n, req);
                    for (std::uint32_t o = 0; o < 0x90u; o += 4u) {
                        if (o % 32u == 0u) std::printf("\n[kt]   +%02X:", o);
                        std::printf(" %08X", m.load32(req + o));
                    }
                    std::printf("\n");
                    req = m.load32(req);
                }
            }
            for (const auto &t : hilos)
                std::printf("[kt] hilo %u sema=%u blocked=%d\n", t.uid, t.sema, t.blocked ? 1 : 0);
        }
        const auto dropped = psprecomp::pes6_dropped_threads();
        if (dropped) std::printf("hilos descartados por cola llena: %zu\n", dropped);
        runtime.report_hle_histogram(20);  // PSPRECOMP_HLE_HISTOGRAM=1
        psprecomp::report_counted_pcs();  // PSPRECOMP_COUNT_PC=0x...,... al salir
    } catch (const std::exception &e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
    return 0;
}

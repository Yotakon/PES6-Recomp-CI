// HLE de sceGe_user para G0: registra y vuelca las display lists en vez de
// dibujarlas. Con esto se mide que comandos/formas usa PES 6 antes de escribir
// el backend (Vulkan).
//
// Los NID y sus nombres salen de pspsdk (BSD 3-clause, pspge.h y
// sceGe_user.S): son hechos de la interfaz, no codigo de otro emulador. Ver
// docs/GE_PROVENANCE.md.
//
//   PES6_GE_LOG=N    registra los N primeros eventos (listas, sync, break)
//   PES6_GE_DUMP=dir vuelca cada lista a dir/list_NNNN.bin
//   PES6_GE_WORDS=N  imprime las N primeras palabras de cada lista
//   PES6_GE_STATE_LOG=1 aplica el estado de cada lista y resume comandos/PRIM
//   PES6_GE_RASTER_LOG=1 rasteriza en CPU y registra triangulos/pixeles por lista
#include <pthread.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "ge/ge_decode.hpp"
#include "ge/ge_formats.hpp"
#include "ge/ge_list.hpp"
#include "ge/ge_present.hpp"
#include "ge/ge_perf.hpp"
#include "ge/ge_raster.hpp"
#include "ge/ge_state.hpp"
#include "psprecomp/runtime.hpp"

namespace psprecomp {
namespace {

constexpr std::uint32_t kEdramBase = 0x04000000u;
constexpr std::uint32_t kEdramSize = 2u * 1024u * 1024u;
constexpr std::size_t kMaxListBytes = 0x10000u;
constexpr std::size_t kDefaultListBytes = 0x4000u;

int g_log_budget = -1;
bool g_dump_enabled = false;
bool g_dump_init = false;
std::string g_dump_dir;
unsigned g_list_index = 0;
unsigned g_words_shown = 0;
std::uint32_t g_next_list_id = 0x2000u;
std::uint32_t g_next_callback_id = 0x3000u;
std::map<std::uint32_t, std::uint32_t> g_list_stall;  // id -> stall
struct PendingList {
    std::uint32_t cbid = 0;
    std::uint32_t arg = 0;
    std::uint32_t list = 0;
};
std::map<std::uint32_t, PendingList> g_pending_lists;  // id -> callback pendiente

// PspGeCallbackData: signal_func, signal_arg, finish_func, finish_arg.
struct GeCallback {
    std::uint32_t signal_func = 0;
    std::uint32_t signal_arg = 0;
    std::uint32_t finish_func = 0;
    std::uint32_t finish_arg = 0;
};
std::map<std::uint32_t, GeCallback> g_callbacks;

// Estado del GE reconstruido. Los registros persisten entre listas; los
// contadores se reinician con ge_state_begin_list en cada captura.
pes6::ge::GeState g_ge_state;

// Runtime para resolver direcciones de vertices (VADDR apunta a RAM/EDRAM del
// guest, no al buffer de comandos). Se instala como lector en ge_raster.
const std::uint8_t *ge_vertex_reader(void *user, std::uint32_t address,
                                     std::size_t length) {
    if (user == nullptr || length == 0u) return nullptr;
    return static_cast<psprecomp::Runtime *>(user)->memory().raw_pointer(address, length);
}

bool raster_log_enabled() {
    static const bool enabled = [] {
        const char *env = std::getenv("PES6_GE_RASTER_LOG");
        return env != nullptr && *env != '\0' && *env != '0';
    }();
    return enabled;
}


// Estructura de una lista ya leida de RAM del guest.
struct CapturedList {
    const std::uint8_t *data = nullptr;
    std::size_t length = 0;
};

// Rasteriza la lista capturada en el framebuffer que dejo sceDisplaySetFrameBuf.
struct FbSnapshot {
    std::uint32_t address = 0, stride = 0, format = 0;
};

void rasterize_captured(psprecomp::Runtime &rt, const CapturedList &captured,
                        std::uint32_t id, std::uint32_t list, const FbSnapshot &fb) {
    if (captured.data == nullptr || captured.length < 4u) return;
    std::uint32_t address = 0, stride = 0, format = 0;
#ifdef PES6_HAVE_VULKAN
    address = fb.address;
    stride = fb.stride;
    format = fb.format;
#else
    (void)fb;
    // Sin backend Vulkan no hay `ge_present` enlazado (CI x86_64 sin Vulkan).
    // Con PES6_GE_RASTER_SCRATCH=1 se sigue en modo de prueba (sin presentador).
#endif
    // Con PES6_GE_RASTER_SCRATCH=1 se rasteriza aunque el juego aun no haya
    // llamado a sceDisplaySetFrameBuf, sobre un framebuffer 512x272 5551 de
    // prueba. Sirve para ver la geometria/colores reales de las listas del
    // arranque sin tocar la presentacion normal.
    static std::vector<std::uint8_t> scratch;
    bool scratch_mode = false;      // hay framebuffer de prueba (sin display)
    bool scratch_zero = false;      // el de prueba es un buffer a cero
    if (stride == 0u) {
        const char *env = std::getenv("PES6_GE_RASTER_SCRATCH");
        if (env == nullptr || *env == '\0' || *env == '0') return;
        // Preferimos el framebuffer que el propio GE acaba de configurar
        // (FBP/FBW/PSM, 0x9C/0x9D/0xD2) sobre un buffer inventado.
        const std::uint32_t ge_fbp = g_ge_state.regs[0x9C] & 0x001FFFF0u;
        const std::uint32_t ge_fbw = g_ge_state.regs[0x9D] & 0xFFFFu;
        const std::uint32_t ge_psm = g_ge_state.regs[0xD2] & 3u;
        if (ge_fbw != 0u) {
            address = 0x04000000u | ge_fbp;
            stride = ge_fbw;
            format = ge_psm;
        } else {
            scratch.assign(512u * 272u * 2u, 0);
            address = 0u;
            stride = 512u;
            format = 1u;
            scratch_zero = true;
        }
        scratch_mode = true;
    }
    const std::uint32_t canon = address & 0x1FFFFFFFu;
    std::uint8_t *base = nullptr;
    std::size_t size = 0;
    std::uint32_t offset = 0;
    if (scratch_zero) {
        base = scratch.data();
        size = scratch.size();
        offset = 0;
    } else if (canon >= 0x08000000u && canon < 0x0A000000u) {
        const auto &ram = rt.memory().bytes();
        base = const_cast<std::uint8_t *>(ram.data());
        size = ram.size();
        offset = canon - 0x08000000u;
    } else if (canon >= 0x04000000u && canon < 0x04400000u) {
        const auto &vram = rt.memory().vram_bytes();
        base = const_cast<std::uint8_t *>(vram.data());
        size = vram.size();
        offset = canon - 0x04000000u;
    }
    if (base == nullptr) return;
    if (std::getenv("PES6_GE_FBLOG") != nullptr) {
        static int n = 0;
        if (n++ < 400) {
            std::uint32_t prims = 0, trx = 0, clr = 0, vt3d = 0;
            for (std::size_t i = 0; i + 4u <= captured.length; i += 4u) {
                const std::uint8_t op = captured.data[i + 3];
                if (op == 0x04u) ++prims;
                if (op == 0xECu) ++trx;
                if (op == 0xD3u && (captured.data[i] & 1u)) ++clr;
            }
            const auto &r = g_ge_state.regs;
            std::fprintf(stderr,
                "[fblog] list=%d display=0x%08X FBP=%06X FBW=%05X PSM=%u ZBP=%06X vtype=%06X prim=%u trx=%u clearmode=%u\n",
                n, address, r[0x9C] & 0xFFFFFFu, r[0x9D] & 0xFFFFFFu, r[0xD2] & 3u,
                r[0x9E] & 0xFFFFFFu, r[0x12] & 0xFFFFFFu, prims, trx, clr);
        }
    }
    {
        pes6::ge::PerfTimer timer(pes6::ge::PerfSlot::RasterCpu);
        pes6::ge::ge_raster_list(g_ge_state, captured.data, captured.length, offset,
                                 stride, format, base, size);
    }
    const auto &stats = pes6::ge::ge_raster_last_stats();
    if (scratch_mode && stats.primitives > 0u) {
        if (const char *out = std::getenv("PES6_GE_RASTER_PPM")) {
            if (FILE *f = std::fopen(out, "wb")) {
                const std::uint32_t bpp = format == 3u ? 4u : 2u;
                std::fprintf(f, "P6\n512 272\n255\n");
                for (std::uint32_t y = 0; y < 272u; ++y) {
                    for (std::uint32_t x = 0; x < 512u; ++x) {
                        std::uint8_t px[4]{};
                        if (x < stride) {
                            const std::size_t at = static_cast<std::size_t>(offset) +
                                (static_cast<std::size_t>(y) * stride + x) * bpp;
                            if (at + bpp <= size) {
                                if (bpp == 2u) {
                                    const auto value = static_cast<std::uint16_t>(
                                        base[at] | (static_cast<std::uint16_t>(base[at + 1u]) << 8u));
                                    pes6::ge::decode_ge16(
                                        value, static_cast<pes6::ge::PixelFormat>(format & 3u), px);
                                } else {
                                    const auto value = static_cast<std::uint32_t>(
                                        base[at] | (static_cast<std::uint32_t>(base[at + 1u]) << 8u) |
                                        (static_cast<std::uint32_t>(base[at + 2u]) << 16u) |
                                        (static_cast<std::uint32_t>(base[at + 3u]) << 24u));
                                    pes6::ge::decode_ge32(value, px);
                                }
                            }
                        }
                        std::fwrite(px, 1, 3, f);
                    }
                }
                std::fclose(f);
            }
        }
    }
    if (raster_log_enabled()) {
        std::fprintf(stderr,
                     "[ge] raster id=%u list=0x%08X fmt=%u stride=%u scratch=%d "
                     "prims=%u verts=%u tris=%u pixels=%llu jumps=%u textured=%u "
                     "tex=%d:%ux%u%s texels=%llu colors=%u/%u distinct=%u "
                     "vcolor=%08X idx=%u transform=%u debug_color=%d ended=%d\n",
                     id, list, format, stride, scratch_mode ? 1 : 0,
                     stats.primitives, stats.vertices, stats.triangles,
                     static_cast<unsigned long long>(stats.pixels), stats.jumps,
                     stats.textured_primitives, stats.texture_format,
                     stats.texture_width, stats.texture_height,
                     stats.texture_swizzled ? "s" : "l",
                     static_cast<unsigned long long>(stats.sampled_texels),
                     stats.colored_primitives, stats.uncolored_primitives,
                     stats.distinct_vertex_colors, stats.first_vertex_color,
                     stats.index_primitives, stats.transform_ignored,
                     stats.used_debug_color ? 1 : 0, stats.ended ? 1 : 0);
    }
}

// El GE de verdad avisa al juego cuando termina una lista; PES 6 recicla sus
// buffers de comandos desde ese callback. Sin invocarlo, el pool se agota, el
// juego limpia el puntero de buffer actual y el escritor revienta en +8.
bool log_event();  // definido abajo

void fire_callback(Runtime &rt, AllegrexContext &caller, std::uint32_t func,
                   std::uint32_t id, std::uint32_t arg) {
    if (func == 0u) return;
    if (const char *off = std::getenv("PES6_GE_CALLBACKS"); off && *off == '0') return;
    AllegrexContext cb{};
    cb.gpr[4] = id;
    cb.gpr[5] = arg;
    cb.gpr[28] = caller.gpr[28];          // gp del modulo
    cb.gpr[29] = (caller.gpr[29] - 0x800u) & ~0xFu;
    cb.gpr[31] = 0u;
    if (!rt.invoke_isolated_aot(func, cb)) {
        std::fprintf(stderr, "[ge] callback 0x%08X no registrado en el AOT\n", func);
        return;
    }
    if (log_event()) {
        std::fprintf(stderr, "[ge] callback 0x%08X id=%u arg=0x%08X\n", func, id, arg);
    }
}

void init_config() {
    if (g_dump_init) return;
    g_dump_init = true;
    if (const char *dir = std::getenv("PES6_GE_DUMP")) {
        g_dump_dir = dir;
        g_dump_enabled = !g_dump_dir.empty();
    }
    if (const char *words = std::getenv("PES6_GE_WORDS")) {
        g_words_shown = static_cast<unsigned>(std::strtoul(words, nullptr, 0));
    }
}

bool log_event() {
    init_config();
    if (g_log_budget < 0) {
        const char *env = std::getenv("PES6_GE_LOG");
        g_log_budget = env ? std::atoi(env) : 0;
    }
    if (g_log_budget <= 0) return false;
    --g_log_budget;
    return true;
}

bool state_log_enabled() {
    static const bool enabled = [] {
        const char *env = std::getenv("PES6_GE_STATE_LOG");
        return env != nullptr && *env != '\0' && *env != '0';
    }();
    return enabled;
}

// Lee hasta `wanted` bytes de RAM del guest, recortando si el puntero cruza el
// final del mapa. Devuelve nullptr si ni una palabra es valida.
const std::uint8_t *read_guest(Runtime &rt, std::uint32_t address,
                               std::size_t wanted, std::size_t &got) {
    got = 0;
    std::size_t length = wanted;
    while (length >= 4u) {
        if (const std::uint8_t *p = rt.memory().raw_pointer(address, length)) {
            got = length;
            return p;
        }
        length /= 2u;
    }
    return nullptr;
}

// Resumen/volcado/traza de una lista (solo diagnostico). Corre en el hilo GE.
void describe_list(const std::uint8_t *data, std::size_t got, const char *tag,
                   std::uint32_t id, std::uint32_t list, std::uint32_t stall) {
    const auto stats = pes6::ge::scan(data, got);
    if (g_dump_enabled) {
        std::string path;
        const auto words = pes6::ge::dump_to_file(data, got, g_dump_dir, g_list_index,
                                            &path);
        std::fprintf(stderr, "[ge] volcada %s (%zu palabras)\n", path.c_str(),
                     words);
    }
    // Solo las primeras listas llevan el JSON de estadisticas (varios cientos de
    // bytes cada una): a 3 listas por frame llenaban el log de Android en minutos.
    static unsigned s_logged = 0;
    if (s_logged < 40u) {
        ++s_logged;
        std::fprintf(stderr, "[ge] %s id=%u list=0x%08X stall=0x%08X %s\n", tag, id,
                     list, stall, stats.json(static_cast<std::uint32_t>(got)).c_str());
    } else if ((++s_logged % 600u) == 0u) {
        std::fprintf(stderr, "[ge] %u listas procesadas (ultima id=%u)\n", s_logged, id);
    }
    if (const char *trace = std::getenv("PES6_GE_TRACE")) {
        const long limit = std::strtol(trace, nullptr, 0);
        if (limit > 0) {
            const auto decoded = pes6::ge::decode(data, got);
            std::fprintf(stderr, "[ge] traza: %s\n",
                         pes6::ge::histogram_json(decoded).c_str());
            const std::size_t show = std::min<std::size_t>(
                static_cast<std::size_t>(limit), decoded.commands.size());
            for (std::size_t i = 0; i < show; ++i) {
                const auto &cmd = decoded.commands[i];
                std::fprintf(stderr, "[ge]   %3zu %-8s imm=0x%06X\n", i,
                             pes6::ge::opcode_name(cmd.opcode), cmd.imm);
            }
        }
    }
    if (g_words_shown > 0u) {
        std::fprintf(stderr, "[ge]   palabras:");
        const std::size_t show = std::min<std::size_t>(g_words_shown, got / 4u);
        for (std::size_t i = 0; i < show; ++i) {
            std::uint32_t w = 0u;
            std::memcpy(&w, data + i * 4u, 4u);
            std::fprintf(stderr, " %08X", w);
        }
        std::fprintf(stderr, "\n");
    }
    ++g_list_index;
}

CapturedList capture_list(Runtime &rt, std::uint32_t list, std::uint32_t stall,
                          const char *tag, std::uint32_t id, bool describe) {
    init_config();
    std::size_t wanted = pes6::ge::guess_length(list, stall, kMaxListBytes);
    if (wanted <= 4u) wanted = kDefaultListBytes;
    std::size_t got = 0;
    const std::uint8_t *data = read_guest(rt, list, wanted, got);
    if (data == nullptr) {
        std::fprintf(stderr, "[ge] %s id=%u lista 0x%08X no legible\n", tag, id,
                     list);
        return {};
    }
    // Con stall=0 no hay longitud: se corta en el terminador habitual de una
    // display list (0x0C000000 fin / 0x0D000000 fin con interrupcion) para no
    // analizar 16 KB de relleno.
    if (stall == 0u) {
        const std::size_t words = got / 4u;
        for (std::size_t i = 0; i < words; ++i) {
            std::uint32_t w = 0u;
            std::memcpy(&w, data + i * 4u, 4u);
            if (w == 0x0C000000u || w == 0x0D000000u) {
                got = (i + 1u) * 4u;
                break;
            }
        }
    }
    if (const char *at = std::getenv("PES6_GE_VRAM_AT")) {
        // Depuracion: vuelca la VRAM al encolar la lista N-esima de VRAM.
        static unsigned s_vram_lists = 0;
        if ((list & 0x1F000000u) == 0x04000000u &&
            ++s_vram_lists == static_cast<unsigned>(std::strtoul(at, nullptr, 0))) {
            if (FILE *fv = std::fopen("/tmp/enq_vram.bin", "wb")) {
                std::fwrite(rt.memory().vram_bytes().data(), 1,
                            rt.memory().vram_bytes().size(), fv);
                std::fclose(fv);
                std::fprintf(stderr, "[ge] VRAM volcada al encolar 0x%08X got=%zu stall=0x%08X\n", list, got, stall);
            }
        }
    }
    if (describe) describe_list(data, got, tag, id, list, stall);
    return {data, got};
}

// ---- Hilo GE -----------------------------------------------------------------
// Una sola cola con un solo consumidor: listas y presentaciones salen en el
// orden en que las encolo el juego. El hilo del juego solo copia la lista y
// vuelve; decodificar, aplicar estado, rasterizar/enviar a Vulkan y presentar
// ocurre aqui. DrawSync/ListSync esperan a que la cola se vacie y entonces
// entregan los FINISH en el hilo del juego (el guest no puede correr aqui).
// PES6_GE_ASYNC=0 deja todo inline como antes.
class GeWorker {
public:
    void post(std::function<void()> fn, bool present) {
        std::unique_lock<std::mutex> lock(mu_);
        if (!started_) {
            started_ = true;
            pthread_attr_t attr;
            pthread_attr_init(&attr);
            pthread_attr_setstacksize(&attr, 4u * 1024u * 1024u);
            pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
            pthread_t tid;
            pthread_create(&tid, &attr, &GeWorker::entry, this);
            pthread_attr_destroy(&attr);
        }
        if (present) {
            idle_.wait(lock, [&] { return presents_ < 2; });
            ++presents_;
        }
        queue_.push_back({std::move(fn), present});
        job_.notify_one();
    }
    void drain() {
        std::unique_lock<std::mutex> lock(mu_);
        if (!started_) return;
        idle_.wait(lock, [&] { return queue_.empty() && !busy_; });
    }

private:
    struct Item {
        std::function<void()> fn;
        bool present;
    };
    static void *entry(void *self) {
        static_cast<GeWorker *>(self)->loop();
        return nullptr;
    }
    void loop() {
        std::unique_lock<std::mutex> lock(mu_);
        for (;;) {
            job_.wait(lock, [&] { return !queue_.empty(); });
            Item item = std::move(queue_.front());
            queue_.pop_front();
            busy_ = true;
            lock.unlock();
            item.fn();
            lock.lock();
            busy_ = false;
            if (item.present) --presents_;
            idle_.notify_all();
        }
    }
    std::mutex mu_;
    std::condition_variable job_, idle_;
    std::deque<Item> queue_;
    bool started_ = false;
    bool busy_ = false;
    int presents_ = 0;
};

GeWorker &ge_worker() {
    static GeWorker *worker = new GeWorker();  // nunca se destruye (hilo desacoplado)
    return *worker;
}

bool ge_async() {
    static const bool enabled = [] {
        const char *env = std::getenv("PES6_GE_ASYNC");
        const bool on = env == nullptr || *env == '\0' || *env != '0';
        std::fprintf(stderr, "[ge] hilo GE %s\n", on ? "activado" : "desactivado (inline)");
        return on;
    }();
    return enabled;
}

// Todo lo que sigue a leer la lista del guest: diagnostico, estado, raster/GPU.
void process_list(psprecomp::Runtime &rt, const std::uint8_t *data, std::size_t length,
                  const char *tag, std::uint32_t id, std::uint32_t list,
                  std::uint32_t stall, const FbSnapshot &fb) {
    describe_list(data, length, tag, id, list, stall);
    const CapturedList captured{data, length};
    const auto decoded = pes6::ge::decode(captured.data, captured.length);
    pes6::ge::ge_state_begin_list(g_ge_state);
    pes6::ge::ge_state_apply_list(g_ge_state, decoded);
    if (state_log_enabled()) {
        std::fprintf(stderr, "[ge] state id=%u list=0x%08X %s\n", id, list,
                     pes6::ge::ge_state_summary(g_ge_state).c_str());
    }
    // Paso 2: rasterizar en CPU sobre el framebuffer actual (sin texturas,
    // blending ni depth) para que el PPM deje de ser negro.
    rasterize_captured(rt, captured, id, list, fb);
}

}  // namespace

void pes6_install_ge(Runtime &rt) {
    pes6::ge::ge_state_reset(g_ge_state);
    pes6::ge::ge_state_global_reset();
    pes6::ge::ge_raster_set_memory_reader(&ge_vertex_reader, &rt);
    const bool verbose = log_event();
    if (verbose) std::fprintf(stderr, "[ge] HLE de sceGe_user instalado (G0)\n");

    rt.register_hle("sceGe_user", 0x1F6752ADu, [](Runtime &, AllegrexContext &c) {
        c.gpr[2] = kEdramSize;
    });
    rt.register_hle("sceGe_user", 0xE47E40E4u, [](Runtime &, AllegrexContext &c) {
        c.gpr[2] = kEdramBase;
    });

    // sceGeListEnQueue(list, stall, cbid, arg) / sceGeListEnQueueHead(...)
    for (std::uint32_t nid : {0xAB49E76Au, 0x1C0D95A6u}) {
        rt.register_hle("sceGe_user", nid, [nid](Runtime &rt_, AllegrexContext &c) {
            const std::uint32_t list = c.gpr[4];
            const std::uint32_t stall = c.gpr[5];
            const std::uint32_t cbid = c.gpr[6];
            // gpr[7] es el PspGeListArgs* (contexto/pilas), NO el argumento del
            // callback: ese es el finish_arg de sceGeSetCallback.
            const std::uint32_t arg = 0u;
            const std::uint32_t id = g_next_list_id++;
            g_list_stall[id] = stall;
            const char *tag = nid == 0xAB49E76Au ? "enqueue" : "enqueue-head";
            const bool async = ge_async();
            const CapturedList captured =
                capture_list(rt_, list, stall, tag, id, !async);
            if (captured.data != nullptr) {
                // El estado se aplica siempre (los registros persisten como en
                // el hardware); el resumen solo se imprime con el log activo.
                FbSnapshot fb;
#ifdef PES6_HAVE_VULKAN
                pes6::ge::pes6_ge_get_framebuffer(fb.address, fb.stride, fb.format);
#endif
                if (async) {
                    // La lista se copia: el juego puede reescribir el buffer en
                    // cuanto vuelva de aqui.
                    std::vector<std::uint8_t> copy(captured.data,
                                                   captured.data + captured.length);
                    Runtime *rt_ptr = &rt_;
                    ge_worker().post(
                        [rt_ptr, copy = std::move(copy), tag, id, list, stall, fb]() {
                            process_list(*rt_ptr, copy.data(), copy.size(), tag, id,
                                         list, stall, fb);
                        },
                        false);
                } else {
                    // Sin hilo: el describe ya corrio en capture_list.
                    const auto decoded = pes6::ge::decode(captured.data, captured.length);
                    pes6::ge::ge_state_begin_list(g_ge_state);
                    pes6::ge::ge_state_apply_list(g_ge_state, decoded);
                    if (state_log_enabled()) {
                        std::fprintf(stderr, "[ge] state id=%u list=0x%08X %s\n", id, list,
                                     pes6::ge::ge_state_summary(g_ge_state).c_str());
                    }
                    rasterize_captured(rt_, captured, id, list, fb);
                }
            }
            // El finish no se dispara aqui: en hardware llega cuando el GE
            // termina la lista, y el juego lo observa con ListSync/DrawSync.
            if (g_callbacks.count(cbid) != 0u) g_pending_lists[id] = {cbid, arg, list};
            c.gpr[2] = id;
        });
    }

    rt.register_hle("sceGe_user", 0xE0D68148u, [](Runtime &rt_, AllegrexContext &c) {
        const std::uint32_t id = c.gpr[4];
        const std::uint32_t stall = c.gpr[5];
        const auto it = g_list_stall.find(id);
        if (log_event()) {
            std::fprintf(stderr, "[ge] update-stall id=%u stall=0x%08X\n", id, stall);
        }
        if (it != g_list_stall.end()) it->second = stall;
        (void)rt_;
        c.gpr[2] = 0u;
    });

    // Sync/draw-sync: aqui es donde el juego espera que la lista haya
    // terminado, asi que es el momento de disparar el finish callback.
    rt.register_hle("sceGe_user", 0x03444EB4u, [](Runtime &rt_, AllegrexContext &c) {
        const std::uint32_t id = c.gpr[4];
        if (log_event()) std::fprintf(stderr, "[ge] sync id=%u mode=%u\n", id, c.gpr[5]);
        ge_worker().drain();
        const auto it = g_pending_lists.find(id);
        if (it != g_pending_lists.end()) {
            const PendingList pending = it->second;
            g_pending_lists.erase(it);
            const auto cb = g_callbacks.find(pending.cbid);
            if (cb != g_callbacks.end()) {
                fire_callback(rt_, c, cb->second.finish_func, pending.cbid,
                              cb->second.finish_arg);
            }
        }
        c.gpr[2] = 0u;
    });
    rt.register_hle("sceGe_user", 0xB287BD61u, [](Runtime &rt_, AllegrexContext &c) {
        if (log_event()) std::fprintf(stderr, "[ge] draw-sync mode=%u\n", c.gpr[4]);
        ge_worker().drain();
        auto pending = std::move(g_pending_lists);
        g_pending_lists.clear();
        for (const auto &entry : pending) {
            const auto cb = g_callbacks.find(entry.second.cbid);
            if (cb != g_callbacks.end()) {
                fire_callback(rt_, c, cb->second.finish_func, entry.second.cbid,
                              cb->second.finish_arg);
            }
        }
        c.gpr[2] = 0u;
    });

    rt.register_hle("sceGe_user", 0xB448EC0Du, [](Runtime &, AllegrexContext &c) {
        if (log_event()) {
            std::fprintf(stderr, "[ge] break mode=%u param=0x%08X\n", c.gpr[4], c.gpr[5]);
        }
        c.gpr[2] = 0u;
    });
    rt.register_hle("sceGe_user", 0x4C06E472u, [](Runtime &, AllegrexContext &c) {
        if (log_event()) std::fprintf(stderr, "[ge] continue\n");
        c.gpr[2] = 0u;
    });

    rt.register_hle("sceGe_user", 0xA4FC06A4u, [](Runtime &rt_, AllegrexContext &c) {
        const std::uint32_t data = c.gpr[4];
        GeCallback cb{};
        if (data != 0u) {
            cb.signal_func = rt_.memory().load32(data);
            cb.signal_arg = rt_.memory().load32(data + 4u);
            cb.finish_func = rt_.memory().load32(data + 8u);
            cb.finish_arg = rt_.memory().load32(data + 12u);
        }
        const std::uint32_t id = g_next_callback_id++;
        g_callbacks[id] = cb;
        if (log_event()) {
            std::fprintf(stderr,
                         "[ge] set-callback id=%u signal=0x%08X finish=0x%08X\n", id,
                         cb.signal_func, cb.finish_func);
        }
        c.gpr[2] = id;
    });
    rt.register_hle("sceGe_user", 0x05DB22CEu, [](Runtime &, AllegrexContext &c) {
        if (log_event()) std::fprintf(stderr, "[ge] unset-callback id=%u\n", c.gpr[4]);
        g_callbacks.erase(c.gpr[4]);
        c.gpr[2] = 0u;
    });

    // 0x08984DEC (caso `sceGeDrawSync` de la tabla 0x089AD7E4 en
    // sub_08984DC0) ya no se parchea aqui: el bloque existe en el AOT y
    // `tools/registro_aot.py --tablas` da de alta los destinos de tabla en el
    // wrapper de la funcion que los contiene.
}

// Interfaz para el bucle del host (play.cpp).
bool pes6_ge_async_enabled() { return ge_async(); }
void pes6_ge_post_present(std::function<void()> job) {
    ge_worker().post(std::move(job), true);
}
void pes6_ge_drain() { ge_worker().drain(); }

}  // namespace psprecomp

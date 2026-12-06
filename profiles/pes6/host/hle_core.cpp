// HLE real del arranque de PES 6: memoria, tiempo, ctrl, display, io y
// primitivas de hilos. Sustituye los stubs generados para estos NID.
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <set>
#include <map>
#include <string>
#include <vector>

#include "psprecomp/runtime.hpp"

#ifdef PES6_HAVE_VULKAN
#include "ge/ge_present.hpp"
#endif
#include "overlay_aot.hpp"
#include "hle_extra.hpp"

namespace psprecomp {
namespace {

// Mapa de RAM del guest (32 MB en 0x08800000-0x0A000000):
//   0x08804000-0x09C0C000  imagen del ELF (filesz 0x1D2070, memsz 0x1408000)
//   0x09C10000-0x09F00000  heap del HLE (crece hacia arriba; ~2,94 MB)
//   0x09F00000-0x0A000000  stacks de hilos y k0/k1
// El heap NO puede empezar en 0x09C00000: el segmento reservado del ELF
// termina en 0x09C0C000 y el juego usa esa zona como bss. PES 6 pide bloques
// de 2.404.352 B al arrancar (medido), asi que el tramo debe ser continuo.
constexpr std::uint32_t kImageStart = 0x08804000u;
constexpr std::uint32_t kImageEnd = 0x09C0C000u;
constexpr std::uint32_t kHeapStart = 0x09C10000u;
constexpr std::uint32_t kHeapEnd = 0x09F00000u;
constexpr std::uint32_t kGuestBase = 0x08800000u;
constexpr std::uint32_t kGuestTop = 0x0A000000u;

std::uint32_t g_heap_next = kHeapStart;           // crece hacia arriba
std::map<std::uint32_t, std::uint32_t> g_blocks;  // uid -> direccion
std::uint32_t g_next_uid = 0x1000u;
std::map<int, FILE *> g_files;
std::set<int> g_devices;  // fds de dispositivos (umd0:, ...) sin fichero host
std::map<int, std::int64_t> g_async_res;
std::map<int, std::string> g_fd_path;

struct OverlayIndexEntry {
    long offset = 0;
    std::uint32_t load = 0;
    std::uint32_t text = 0;
    std::uint32_t data = 0;
    std::string name;
};
std::map<int, std::vector<OverlayIndexEntry>> g_overlay_index;
std::map<std::uint32_t, std::string> g_aot_por_base;

// Lee el TOC de over.afs (36 pares bloque,n_bloques de 8 B) y la cabecera MWo3
// de cada modulo. En el fichero, offset = bloque * 0x800.
void construir_indice_overlays(int fd, FILE *f) {
    const long pos = std::ftell(f);
    unsigned char toc[0x24 * 8];
    if (std::fseek(f, 0, SEEK_SET) != 0 ||
        std::fread(toc, 1, sizeof(toc), f) != sizeof(toc)) {
        std::fseek(f, pos, SEEK_SET);
        return;
    }
    std::vector<OverlayIndexEntry> indice;
    for (std::size_t i = 0; i < 0x24; ++i) {
        std::uint32_t bloque = 0, nbloques = 0;
        std::memcpy(&bloque, toc + i * 8, 4);
        std::memcpy(&nbloques, toc + i * 8 + 4, 4);
        if (bloque == 0u || nbloques == 0u) continue;
        OverlayIndexEntry e;
        e.offset = static_cast<long>(bloque) * 0x800L;
        if (std::fseek(f, e.offset, SEEK_SET) != 0) continue;
        unsigned char hdr[0x80];
        if (std::fread(hdr, 1, sizeof(hdr), f) != sizeof(hdr)) continue;
        if (std::memcmp(hdr, "MWo3", 4) != 0) continue;
        std::memcpy(&e.load, hdr + 0x08, 4);
        std::memcpy(&e.text, hdr + 0x0C, 4);
        std::memcpy(&e.data, hdr + 0x10, 4);
        char nombre[0x41];
        std::memcpy(nombre, hdr + 0x20, 0x40);
        nombre[0x40] = '\0';
        const std::size_t n = std::strlen(nombre);
        if (n < 4u || std::strcmp(nombre + n - 4u, ".ovl") != 0) continue;
        if (e.load < 0x08800000u || e.load >= 0x0A000000u) continue;
        if (e.text > 8u * 1024u * 1024u || e.data > 8u * 1024u * 1024u) continue;
        e.name.assign(nombre, n - 4u);
        indice.push_back(e);
    }
    std::fseek(f, pos, SEEK_SET);
    if (!indice.empty()) {
        g_overlay_index[fd] = std::move(indice);
        std::fprintf(stderr, "[ovl] indice %zu modulos (fd=%d)\n",
                     g_overlay_index[fd].size(), fd);
    }
}

// El cargador del juego abre over.afs, hace seek al modulo y lee su cabecera
// MWo3 en RAM. Aprovechamos ese read para registrar el AOT del overlay antes de
// que el juego lo copie a su direccion de carga. Registrar por direccion es
// suficiente: las funciones se resuelven por PC, no por contenido del buffer.
bool procesar_cabecera_overlay(Runtime &rt, const std::uint8_t *hdr) {
    std::uint32_t load = 0, text = 0, data = 0;
    std::memcpy(&load, hdr + 0x08, 4);
    std::memcpy(&text, hdr + 0x0C, 4);
    std::memcpy(&data, hdr + 0x10, 4);
    if (load < 0x08800000u || load >= 0x0A000000u) return false;
    if (text == 0u || text > 8u * 1024u * 1024u || data > 8u * 1024u * 1024u) return false;
    char nombre[0x41];
    std::memcpy(nombre, hdr + 0x20, 0x40);
    nombre[0x40] = '\0';
    const std::size_t n = std::strlen(nombre);
    if (n < 4u || std::strcmp(nombre + n - 4u, ".ovl") != 0) return false;
    nombre[n - 4u] = '\0';
    pes6_note_overlay_module(nombre, load, text, data);
    const auto prev = g_aot_por_base.find(load);
    const bool ya = prev != g_aot_por_base.end() && prev->second == nombre;
    bool ok = ya;
    if (!ya) {
        ok = registrar_overlay_aot(rt, nombre);
        if (ok) g_aot_por_base[load] = nombre;
    }
    std::fprintf(stderr, "[ovl] %s %s load=0x%08X text=0x%X data=0x%X\n",
                 ok ? (ya ? "AOT (ya)" : "AOT") : "sin AOT", nombre, load,
                 text, data);
    return true;
}

void registrar_overlay_desde_lectura(Runtime &rt, const std::uint8_t *dst,
                                     std::size_t got) {
    if (dst == nullptr || got < 0x80u) return;
    // El loader puede leer el afs en bloques grandes (o desde el inicio del
    // fichero), asi que la cabecera MWo3 puede caer en cualquier offset
    // alineado del buffer, no solo en los primeros 0x100. Se registran todas
    // las cabeceras validas de la lectura.
    for (std::size_t off = 0; off + 0x80u <= got; off += 4u) {
        if (std::memcmp(dst + off, "MWo3", 4) == 0) {
            (void)procesar_cabecera_overlay(rt, dst + off);
        }
    }
}

// ---- semaforos y esperas (scheduler cooperativo del host) ----
struct SemaState {
    std::uint32_t count = 0;
    std::deque<std::uint32_t> waiters;
};
std::map<std::uint32_t, SemaState> g_semas;
std::uint32_t g_next_sema = 0x3000u;
struct BlockInfo {
    bool active = false;
    bool delay = false;
    std::uint32_t sema = 0;
    std::uint64_t wake_us = 0;
    std::uint32_t uid = 0;
} g_block;
std::deque<std::uint32_t> g_woken;

int g_next_fd = 3;
std::uint32_t g_buttons = 0;
// Reloj de video: 60 Hz. Los hilos que esperan vblank se duermen hasta el
// siguiente borde en vez de girar.
std::uint64_t now_us();
constexpr std::uint64_t kFrameUs = 1000000u / 60u;
std::uint64_t g_frame_next_us = 0;
std::uint32_t g_framebuf = 0;
bool g_frame_pending = false;
std::uint32_t g_framebuf_width = 0;
std::uint32_t g_framebuf_format = 0;
std::uint32_t g_display_mode = 0;

std::uint64_t siguiente_vblank() {
    const std::uint64_t now = now_us();
    if (g_frame_next_us <= now) {
        g_frame_next_us = now + kFrameUs;
    } else {
        g_frame_next_us += kFrameUs;
    }
    return g_frame_next_us;
}
struct ThreadInfo { std::uint32_t entry; std::uint32_t arg; std::string name; };
std::map<std::uint32_t, ThreadInfo> g_threads;
std::map<std::uint32_t, std::uint32_t> g_thread_priority;

struct EventFlagState {
    std::uint32_t attr = 0;
    std::uint32_t init_bits = 0;
    std::uint32_t bits = 0;
    std::string name;
    struct Waiter { std::uint32_t uid; std::uint32_t bits; std::uint32_t wait; };
    std::deque<Waiter> waiters;
};
std::map<std::uint32_t, EventFlagState> g_events;
std::uint32_t g_next_event = 0x4000u;

struct CallbackState { std::uint32_t function = 0; std::uint32_t arg = 0; };
std::map<std::uint32_t, CallbackState> g_callbacks;
std::uint32_t g_next_callback = 0x4200u;
struct AlarmState { std::uint32_t handler = 0; std::uint32_t arg = 0; std::uint32_t delay = 0; };
std::map<std::uint32_t, AlarmState> g_alarms;
std::uint32_t g_next_alarm = 0x4400u;
// Cola de hilos arrancados: el boot crea y arranca varios seguidos, asi que una
// sola ranura perdia todos menos el ultimo.
constexpr std::size_t kPendingMax = 16;
struct PendingThread { std::uint32_t uid = 0, entry = 0, arglen = 0, argp = 0; };
PendingThread g_pending[kPendingMax];
std::size_t g_pending_head = 0, g_pending_tail = 0;
std::size_t g_pending_dropped = 0;
std::uint16_t g_lx = 128, g_ly = 128;

const auto g_t0 = std::chrono::steady_clock::now();

// PES6_TIME_SCALE acelera el reloj emulado (depuracion de arranque): con
// 1000 los vblank y delays vencen al instante sin cambiar la logica.
std::uint64_t time_scale() {
    static const std::uint64_t escala = [] {
        const char *t = std::getenv("PES6_TIME_SCALE");
        const auto v = t != nullptr ? std::strtoull(t, nullptr, 0) : 0u;
        return v != 0u ? v : 1u;
    }();
    return escala;
}

std::uint64_t now_us() {
    const auto d = std::chrono::steady_clock::now() - g_t0;
    return std::chrono::duration_cast<std::chrono::microseconds>(d).count() * time_scale();
}

std::string translate(const std::string &path) {
    std::string p = path;
    const std::string disc = "disc0:/PSP_GAME/USRDIR/";
    const std::string ms = "ms0:/PSP/SAVEDATA/";
    if (p.rfind(disc, 0) == 0) return "assets/" + p.substr(disc.size());
    if (p.rfind("disc0:", 0) == 0) return "assets/" + p.substr(6);
    if (p.rfind(ms, 0) == 0) return "assets/ms0/" + p.substr(ms.size());
    if (p.rfind("ms0:", 0) == 0) return "assets/ms0/" + p.substr(4);
    return "assets/" + p;
}

void ret0(AllegrexContext &ctx, std::uint32_t value = 0u) { ctx.gpr[2] = value; }

// ---- helpers de ficheros (sincronos y asincronos comparten camino) ----
int abrir_archivo(Runtime &rt, std::uint32_t path_ptr, int flags) {
    const std::string path = rt.memory().read_c_string(path_ptr, 512);
    // umd0: y otros dispositivos: abrir "existe" aunque no haya fichero host.
    if (!path.empty() && (path.back() == ':' || path.rfind("umd0:", 0) == 0)) {
        const int fd = g_next_fd++;
        g_devices.insert(fd);
        g_fd_path[fd] = path;
        std::fprintf(stderr, "[hle] open dispositivo '%s' fd=%d\n", path.c_str(), fd);
        return fd;
    }
    const std::string host = translate(path);
    const char *mode = (flags & 3) == 1 ? "rb" : (flags & 3) == 2 ? "wb" : "rb+";
    FILE *f = std::fopen(host.c_str(), mode);
    if (f == nullptr) {
        std::fprintf(stderr, "[hle] open FAIL '%s' -> %s (flags %d)\n",
                     path.c_str(), host.c_str(), flags);
        return -1;
    }
    const int fd = g_next_fd++;
    g_files[fd] = f;
    g_fd_path[fd] = path;
    std::fprintf(stderr, "[hle] open '%s' fd=%d\n", path.c_str(), fd);
    if (path.size() >= 8u && path.compare(path.size() - 8u, 8u, "over.afs") == 0) {
        construir_indice_overlays(fd, f);
    }
    return fd;
}

std::int64_t leer_archivo(Runtime &rt, int fd, std::uint32_t dst_addr,
                          std::uint32_t len, std::uint32_t caller_ra = 0u) {
    // Dispositivo (umd0:): no hay datos, pero devolver 0 deja al juego en un
    // bucle "leer hasta completar". Se entrega la longitud pedida a cero.
    if (g_devices.count(fd) != 0) {
        if (auto *dst = rt.memory().raw_pointer(dst_addr, len)) std::memset(dst, 0, len);
        return static_cast<std::int64_t>(len);
    }
    const auto it = g_files.find(fd);
    if (it == g_files.end()) return -1;
    auto *dst = rt.memory().raw_pointer(dst_addr, len);
    if (dst == nullptr) return -1;
    const long inicio = std::ftell(it->second);
    const std::size_t got = std::fread(dst, 1, len, it->second);
    const long fin = inicio + static_cast<long>(got);
    bool por_indice = false;
    const auto oi = g_overlay_index.find(fd);
    if (oi != g_overlay_index.end() && got != 0u) {
        for (const auto &e : oi->second) {
            // El loader puede leer la cabecera entera o empezar en +0x80;
            // cualquier lectura que solape la cabecera MWo3 vale.
            if (inicio < e.offset + 0x100 && fin > e.offset) {
                pes6_note_overlay_module(e.name.c_str(), e.load, e.text, e.data);
                const bool ok = registrar_overlay_aot(rt, e.name.c_str());
                std::fprintf(stderr,
                             "[ovl] %s %s load=0x%08X text=0x%X data=0x%X "
                             "off=0x%lX ra=0x%08X\n",
                             ok ? "AOT" : "sin AOT", e.name.c_str(), e.load,
                             e.text, e.data, e.offset, caller_ra);
                por_indice = true;
            }
        }
    }
    if (std::getenv("PES6_IO_LOG")) {
        std::fprintf(stderr, "[io] fd=%d len=%u got=%zu pos=%ld start=0x%lX ra=0x%08X '%s'\n",
                     fd, len, got, fin, static_cast<unsigned long>(inicio),
                     caller_ra,
                     g_fd_path.count(fd) ? g_fd_path[fd].c_str() : "?");
    }
    if (got && !por_indice) registrar_overlay_desde_lectura(rt, dst, got);
    return static_cast<std::int64_t>(got);
}

std::int64_t buscar_archivo(int fd, std::int32_t off, int whence) {
    const auto it = g_files.find(fd);
    if (it == g_files.end()) return -1;
    std::fseek(it->second, off, whence);
    const long pos = std::ftell(it->second);
    if (std::getenv("PES6_IO_LOG")) {
        std::fprintf(stderr, "[io] seek fd=%d off=%d whence=%d -> %ld\n", fd, off,
                     whence, pos);
    }
    return static_cast<std::int64_t>(pos);
}

std::int64_t cerrar_archivo(int fd) {
    const auto it = g_files.find(fd);
    if (it != g_files.end()) {
        std::fclose(it->second);
        g_files.erase(it);
    }
    g_fd_path.erase(fd);
    g_devices.erase(fd);
    // No borrar g_async_res: el juego hace sceIoCloseAsync y luego
    // sceIoWaitAsyncCB; si se borra la entrada, el wait devuelve -1 y el hilo
    // se queda girando (visto en 0x08998AA4 con 10 M de esperas).
    g_overlay_index.erase(fd);
    return 0;
}

void completar_async(Runtime &rt, std::uint32_t res_ptr, std::int64_t value) {
    if (res_ptr == 0u) return;
    rt.memory().store32(res_ptr, static_cast<std::uint32_t>(value));
    rt.memory().store32(res_ptr + 4u,
                        static_cast<std::uint32_t>(
                            static_cast<std::uint64_t>(value) >> 32u));
}

}  // namespace

bool pes6_procesar_cabecera_ram(Runtime &rt, std::uint32_t addr) {
    auto *hdr = rt.memory().raw_pointer(addr, 0x80u);
    if (hdr == nullptr) return false;
    return procesar_cabecera_overlay(rt, hdr);
}

// Puntos de montaje del gestor propio del juego:
//   0x08879D74: a1 (gpr[5]) = buffer con la imagen MWo3.
//   0x0887A17C: a0 (gpr[4]) = base del area ya copiada.
//   0x0887A040: descriptor; [a0+0x44] = puntero a la imagen.
void pes6_hook_overlay_mount(Runtime &rt, AllegrexContext &ctx,
                             std::uint32_t pc) {
    switch (pc) {
    case 0x08879D74u:
        (void)pes6_procesar_cabecera_ram(rt, ctx.gpr[5]);
        break;
    case 0x0887A17Cu:
        (void)pes6_procesar_cabecera_ram(rt, ctx.gpr[4]);
        break;
    case 0x0887A040u: {
        const std::uint32_t desc = ctx.gpr[4];
        if (desc != 0u) {
            const std::uint32_t img = rt.memory().load32(desc + 0x44u);
            (void)pes6_procesar_cabecera_ram(rt, img);
        }
        break;
    }
    default:
        break;
    }
}

bool pes6_take_woken(std::uint32_t *uid) {
    if (g_woken.empty()) return false;
    *uid = g_woken.front();
    g_woken.pop_front();
    return true;
}

// Cualquier `jr $ra` del .text puede ser destino de un puntero de funcion que
// el analisis estatico no ve. Registrarlos como retorno evita parar el arranque
// en hojas triviales (p. ej. 0x08854370).
std::map<std::uint32_t, std::uint32_t> leaf_jump_targets;

void pes6_register_leaf_returns(Runtime &rt) {
    static void (*const leaf)(Runtime &, AllegrexContext &) =
        [](Runtime &, AllegrexContext &ctx) { ctx.pc = ctx.gpr[31]; };
    static void (*const jump_thunk)(Runtime &, AllegrexContext &) =
        [](Runtime &, AllegrexContext &ctx) {
            const auto it = leaf_jump_targets.find(ctx.pc);
            ctx.pc = it == leaf_jump_targets.end() ? ctx.gpr[31] : it->second;
        };
    constexpr std::uint32_t lo = 0x08804000u, hi = 0x08998A0Cu;
    std::size_t n = 0;
    for (std::uint32_t a = lo; a < hi; a += 4u) {
        const std::uint32_t w = rt.memory().load32(a);
        if (w == 0x03E00008u && !rt.has_function(a)) {
            rt.register_function(a, leaf, "leaf_jr_ra");
            ++n;
        } else if ((w >> 26u) == 2u && !rt.has_function(a)) {
            // Thunk `j destino`: se usa como puntero de funcion en tablas.
            const std::uint32_t target = ((a + 4u) & 0xF0000000u) | ((w & 0x03FFFFFFu) << 2u);
            leaf_jump_targets[a] = target;
            rt.register_function(a, jump_thunk, "leaf_jmp");
            ++n;
        }
    }
    std::fprintf(stderr, "[hle] %zu hojas jr $ra registradas\n", n);
}

// El scheduler pregunta por que se detuvo el hilo actual.
bool pes6_take_block(std::uint32_t *uid, std::uint32_t *sema, bool *is_delay,
                     std::uint64_t *wake_us) {
    if (!g_block.active) return false;
    *uid = g_block.uid;
    *sema = g_block.sema;
    *is_delay = g_block.delay;
    *wake_us = g_block.wake_us;
    g_block.active = false;
    return true;
}

void pes6_wake_sema(std::uint32_t sema, std::uint32_t uid) {
    (void)uid;
    auto it = g_semas.find(sema);
    if (it != g_semas.end() && !it->second.waiters.empty()) it->second.waiters.pop_front();
}

bool pes6_take_pending_thread(std::uint32_t *uid, std::uint32_t *entry,
                              std::uint32_t *arglen, std::uint32_t *argp) {
    if (g_pending_head == g_pending_tail) return false;
    const PendingThread &slot = g_pending[g_pending_head % kPendingMax];
    ++g_pending_head;
    *uid = slot.uid;
    *entry = slot.entry;
    *arglen = slot.arglen;
    *argp = slot.argp;
    return true;
}

// Reloj unico del host: lo usan tanto el HLE como el scheduler (antes cada uno
// tenia su t0 y los vencimientos se comparaban con escalas distintas).
std::uint64_t pes6_now_us() { return now_us(); }
std::uint64_t pes6_time_scale() { return time_scale(); }

bool pes6_take_frame_pending() {
    const bool pending = g_frame_pending;
    g_frame_pending = false;
    return pending;
}

// Duerme al hilo del guest (no al de host): el scheduler pasa a otro hilo y
// vuelve cuando vence, igual que una espera del kernel de PSP.
void pes6_delay_us(Runtime &rt, std::uint64_t us) {
    if (us == 0u) return;
    g_block = {true, true, 0u, now_us() + us,
               static_cast<std::uint32_t>(runtime_thread_uid())};
    rt.request_yield();
}

std::size_t pes6_dropped_threads() { return g_pending_dropped; }

bool event_matches(std::uint32_t value, std::uint32_t bits, std::uint32_t wait) {
    return (wait & 1u) != 0u ? (value & bits) != 0u : (value & bits) == bits;
}

void install_thread_extras(Runtime &rt) {
    const auto wake_events = [](EventFlagState &flag) {
        for (auto it = flag.waiters.begin(); it != flag.waiters.end();) {
            if (event_matches(flag.bits, it->bits, it->wait)) {
                g_woken.push_back(it->uid);
                it = flag.waiters.erase(it);
            } else {
                ++it;
            }
        }
    };

    // Event flags reales (las entradas viejas quedan sustituidas al final).
    rt.register_hle("ThreadManForUser", 0x55C20A00u, [](Runtime &rt, AllegrexContext &c) {
        const std::uint32_t uid = g_next_event++;
        EventFlagState flag;
        flag.attr = c.gpr[5];
        flag.init_bits = c.gpr[6];
        flag.bits = c.gpr[6];
        flag.name = rt.memory().read_c_string(c.gpr[4], 32);
        g_events[uid] = std::move(flag);
        c.gpr[2] = uid;
    });
    rt.register_hle("ThreadManForUser", 0x1FB15A32u, [wake_events](Runtime &, AllegrexContext &c) {
        auto it = g_events.find(c.gpr[4]);
        if (it != g_events.end()) {
            it->second.bits |= c.gpr[5];
            wake_events(it->second);
        }
        c.gpr[2] = 0u;
    });
    rt.register_hle("ThreadManForUser", 0x812346E4u, [](Runtime &, AllegrexContext &c) {
        auto it = g_events.find(c.gpr[4]);
        if (it != g_events.end()) it->second.bits &= ~c.gpr[5];
        c.gpr[2] = 0u;
    });
    rt.register_hle("ThreadManForUser", 0x402FCF22u, [](Runtime &rt, AllegrexContext &c) {
        auto it = g_events.find(c.gpr[4]);
        if (it == g_events.end()) { c.gpr[2] = 0x80020130u; return; }
        EventFlagState &flag = it->second;
        const std::uint32_t bits = c.gpr[5];
        const std::uint32_t wait = c.gpr[6];
        if (event_matches(flag.bits, bits, wait)) {
            if (c.gpr[7]) rt.memory().store32(c.gpr[7], flag.bits);
            if ((wait & 0x20u) != 0u) flag.bits &= ~bits;
            c.gpr[2] = 0u;
            return;
        }
        const std::uint32_t timeout_ptr = rt.memory().load32(c.gpr[29] + 16u);
        if (timeout_ptr != 0u && rt.memory().load32(timeout_ptr) == 0u) {
            c.gpr[2] = 0x8002012Eu;  // timeout 0 y no listo
            return;
        }
        flag.waiters.push_back({static_cast<std::uint32_t>(runtime_thread_uid()),
                                bits, wait});
        g_block = {true, false, 0u, 0u,
                   static_cast<std::uint32_t>(runtime_thread_uid())};
        rt.request_yield();
        if (c.gpr[7]) rt.memory().store32(c.gpr[7], flag.bits);
        c.gpr[2] = 0u;
    });
    rt.register_hle("ThreadManForUser", 0xEF9E4C70u, [](Runtime &, AllegrexContext &c) {
        g_events.erase(c.gpr[4]);
        c.gpr[2] = 0u;
    });
    rt.register_hle("ThreadManForUser", 0xA66B0120u, [](Runtime &rt, AllegrexContext &c) {
        auto it = g_events.find(c.gpr[4]);
        const std::uint32_t info = c.gpr[5];
        if (it == g_events.end() || info == 0u) { c.gpr[2] = 0x80020130u; return; }
        rt.memory().store32(info + 0u, 52u);
        for (std::uint32_t i = 0u; i < 32u; ++i) {
            rt.memory().store8(info + 4u + i,
                               i < it->second.name.size()
                                   ? static_cast<std::uint8_t>(it->second.name[i]) : 0u);
        }
        rt.memory().store32(info + 36u, it->second.attr);
        rt.memory().store32(info + 40u, it->second.init_bits);
        rt.memory().store32(info + 44u, it->second.bits);
        rt.memory().store32(info + 48u, static_cast<std::uint32_t>(it->second.waiters.size()));
        c.gpr[2] = 0u;
    });

    // Callbacks y alarmas: se aceptan y se registran; CheckCallback los ejecuta.
    rt.register_hle("ThreadManForUser", 0xE81CAF8Fu, [](Runtime &rt, AllegrexContext &c) {
        const std::uint32_t uid = g_next_callback++;
        g_callbacks[uid] = {c.gpr[5], c.gpr[6]};
        std::fprintf(stderr, "[hle] callback '%s' uid=%u\n",
                     rt.memory().read_c_string(c.gpr[4], 32).c_str(), uid);
        c.gpr[2] = uid;
    });
    rt.register_hle("ThreadManForUser", 0xEDBA5844u, [](Runtime &, AllegrexContext &c) {
        g_callbacks.erase(c.gpr[4]);
        c.gpr[2] = 0u;
    });
    rt.register_hle("ThreadManForUser", 0x349D6D6Cu, [](Runtime &rt, AllegrexContext &c) {
        for (const auto &[uid, cb] : g_callbacks) {
            if (!cb.function || !rt.has_function(cb.function)) continue;
            AllegrexContext ctx{};
            ctx.pc = cb.function;
            ctx.gpr[4] = c.gpr[4];
            ctx.gpr[5] = cb.arg;
            ctx.gpr[29] = 0x09F00000u;
            (void)rt.invoke_isolated_aot(cb.function, ctx);
            (void)uid;
            break;
        }
        c.gpr[2] = 0u;
    });
    rt.register_hle("ThreadManForUser", 0x6652B8CAu, [](Runtime &, AllegrexContext &c) {
        const std::uint32_t uid = g_next_alarm++;
        g_alarms[uid] = {c.gpr[4], c.gpr[5], c.gpr[6]};
        c.gpr[2] = uid;
    });
    rt.register_hle("ThreadManForUser", 0x7E65B999u, [](Runtime &, AllegrexContext &c) {
        g_alarms.erase(c.gpr[4]);
        c.gpr[2] = 0u;
    });

    // Hilos: prioridad, dormir/despertar, salir y borrar.
    rt.register_hle("ThreadManForUser", 0x94AA61EEu, [](Runtime &, AllegrexContext &c) {
        const auto it = g_thread_priority.find(c.gpr[4]);
        c.gpr[2] = it == g_thread_priority.end() ? 0x20u : it->second;
    });
    rt.register_hle("ThreadManForUser", 0x71BC9871u, [](Runtime &, AllegrexContext &c) {
        g_thread_priority[c.gpr[4]] = c.gpr[5];
        c.gpr[2] = 0u;
    });
    rt.register_hle("ThreadManForUser", 0x9ACE131Eu, [](Runtime &rt, AllegrexContext &c) {
        g_block = {true, true, 0u, UINT64_MAX,
                   static_cast<std::uint32_t>(runtime_thread_uid())};
        rt.request_yield();
        c.gpr[2] = 0u;
    });
    rt.register_hle("ThreadManForUser", 0xD59EAD2Fu, [](Runtime &, AllegrexContext &c) {
        g_woken.push_back(c.gpr[4]);
        c.gpr[2] = 0u;
    });
    rt.register_hle("ThreadManForUser", 0xAA73C935u, [](Runtime &, AllegrexContext &c) {
        c.pc = 0u;
        c.gpr[2] = 0u;
    });
    for (std::uint32_t nid : {0x9FA03CD3u, 0x383F7BCCu}) {
        rt.register_hle("ThreadManForUser", nid, [](Runtime &, AllegrexContext &c) {
            g_threads.erase(c.gpr[4]);
            g_thread_priority.erase(c.gpr[4]);
            if (c.gpr[4] == static_cast<std::uint32_t>(runtime_thread_uid())) c.pc = 0u;
            c.gpr[2] = 0u;
        });
    }
    rt.register_hle("ThreadManForUser", 0x28B6489Cu, [](Runtime &, AllegrexContext &c) {
        auto it = g_semas.find(c.gpr[4]);
        if (it != g_semas.end()) {
            for (std::uint32_t uid : it->second.waiters) g_woken.push_back(uid);
            g_semas.erase(it);
        }
        c.gpr[2] = 0u;
    });
    rt.register_hle("ThreadManForUser", 0xBC6FEBC5u, [](Runtime &rt, AllegrexContext &c) {
        const auto it = g_semas.find(c.gpr[4]);
        const std::uint32_t info = c.gpr[5];
        if (it == g_semas.end() || info == 0u) { c.gpr[2] = 0x80020130u; return; }
        rt.memory().store32(info + 0u, 56u);
        rt.memory().zero(info + 4u, 32u);
        rt.memory().store32(info + 36u, 0u);
        rt.memory().store32(info + 40u, it->second.count);
        rt.memory().store32(info + 44u, it->second.count);
        rt.memory().store32(info + 48u, 0x7FFFFFFFu);
        rt.memory().store32(info + 52u, static_cast<std::uint32_t>(it->second.waiters.size()));
        c.gpr[2] = 0u;
    });
    rt.register_hle("ThreadManForUser", 0x6D212BACu, [](Runtime &rt, AllegrexContext &c) {
        const auto it = g_semas.find(c.gpr[4]);
        if (it == g_semas.end()) { c.gpr[2] = 0x800201A8u; return; }
        auto &sema = it->second;
        const std::uint32_t need = c.gpr[5] == 0u ? 1u : c.gpr[5];
        if (sema.count >= need) { sema.count -= need; c.gpr[2] = 0u; return; }
        sema.waiters.push_back(static_cast<std::uint32_t>(runtime_thread_uid()));
        g_block = {true, false, c.gpr[4], 0u,
                   static_cast<std::uint32_t>(runtime_thread_uid())};
        rt.request_yield();
        c.gpr[2] = 0u;
    });
}

void pes6_install_core_hle(Runtime &rt) {
    auto &mem = rt.memory();

    // ---- SysMemUserForUser -------------------------------------------------
    rt.register_hle("SysMemUserForUser", 0x7591C7DBu, [](Runtime &, AllegrexContext &c) { ret0(c); });
    rt.register_hle("SysMemUserForUser", 0xF77D77CBu, [](Runtime &, AllegrexContext &c) { ret0(c); });
    // SceUID sceKernelAllocPartitionMemory(partitionid, name, type, size, addr)
    // a0=particion, a1=nombre, a2=tipo (0 bajo, 1 alto, 2 direccion), a3=tamano,
    // 5o argumento (direccion) en la pila.
    rt.register_hle("SysMemUserForUser", 0x237DBD4Fu, [](Runtime &rt, AllegrexContext &c) {
        const std::uint32_t type = c.gpr[6];
        // El 5o argumento (alineacion, p. ej. 0x1000) viaja en $t0 en las
        // llamadas de Sony; con type=3 hay que respetarlo.
        const std::uint32_t align = std::max<std::uint32_t>(c.gpr[8], 64u);
        const std::uint32_t size = (c.gpr[7] + align - 1u) & ~(align - 1u);
        std::uint32_t addr;
        if (type == 2u) {
            addr = rt.memory().load32(c.gpr[29] + 16u);
            if (addr < kGuestBase || addr + size > kGuestTop ||
                (addr < kImageEnd && addr + size > kImageStart)) {
                std::fprintf(stderr, "[hle] alloc type=2 rechazado: 0x%08X+%u fuera de rango\n",
                             addr, size);
                ret0(c, 0u);
                return;
            }
        } else if (g_heap_next + size > kHeapEnd) {
            std::fprintf(stderr, "[hle] heap HLE agotado: pide %u B en 0x%08X (fin 0x%08X)\n",
                         size, g_heap_next, kHeapEnd);
            ret0(c, 0u);
            return;
        } else {
            addr = (g_heap_next + align - 1u) & ~(align - 1u);
            g_heap_next = addr + size;
        }
        const std::uint32_t uid = g_next_uid++;
        g_blocks[uid] = addr;
        std::fprintf(stderr, "[hle] alloc type=%u %u B -> 0x%08X (uid %u)\n",
                     type, size, addr, uid);
        ret0(c, uid);
    });
    rt.register_hle("SysMemUserForUser", 0x9D9A5BA1u, [](Runtime &, AllegrexContext &c) {
        const auto it = g_blocks.find(c.gpr[4]);
        ret0(c, it == g_blocks.end() ? 0u : it->second);
    });
    rt.register_hle("SysMemUserForUser", 0xB6D61D02u, [](Runtime &, AllegrexContext &c) { ret0(c); });
    rt.register_hle("SysMemUserForUser", 0x13A5ABEFu, [](Runtime &rt, AllegrexContext &c) {
        std::string fmt = rt.memory().read_c_string(c.gpr[4], 512);
        std::string out;
        std::uint32_t args[4] = {c.gpr[5], c.gpr[6], c.gpr[7], 0u};
        int next = 0;
        for (std::size_t i = 0; i < fmt.size(); ++i) {
            if (fmt[i] != '%' || i + 1 >= fmt.size()) { out.push_back(fmt[i]); continue; }
            const char spec = fmt[++i];
            if (spec == '%') { out.push_back('%'); continue; }
            const std::uint32_t v = next < 3 ? args[next++] : 0u;
            char buf[64];
            if (spec == 's') std::snprintf(buf, sizeof buf, "%s", rt.memory().read_c_string(v, 256).c_str());
            else if (spec == 'c') std::snprintf(buf, sizeof buf, "%c", static_cast<char>(v));
            else if (spec == 'x') std::snprintf(buf, sizeof buf, "%x", v);
            else if (spec == 'p') std::snprintf(buf, sizeof buf, "%08x", v);
            else if (spec == 'u') std::snprintf(buf, sizeof buf, "%u", v);
            else std::snprintf(buf, sizeof buf, "%d", static_cast<int>(v));
            out += buf;
        }
        std::fputs(out.c_str(), stderr);
        ret0(c, static_cast<std::uint32_t>(out.size()));
    });

    // ---- cache / utilidades ------------------------------------------------
    for (std::uint32_t nid : {0x79D1C3FAu, 0x920F104Au, 0xBFA98062u, 0x3EE30821u,
                              0x6AD345D7u, 0x37FB5C42u}) {
        rt.register_hle("UtilsForUser", nid, [](Runtime &, AllegrexContext &c) { ret0(c); });
    }
    rt.register_hle("Kernel_Library", 0x092968F4u, [](Runtime &, AllegrexContext &c) { ret0(c); });
    rt.register_hle("Kernel_Library", 0x5F10D406u, [](Runtime &, AllegrexContext &c) { ret0(c); });

    rt.register_hle("sceDmac", 0x617F3FE6u, [](Runtime &rt, AllegrexContext &c) {
        const std::uint32_t dst = c.gpr[4], src = c.gpr[5], len = c.gpr[6];
        auto *d = rt.memory().raw_pointer(dst, len);
        const auto *s = rt.memory().raw_pointer(src, len);
        if (d && s) std::memmove(d, s, len);
        ret0(c);
    });

    // ---- tiempo ------------------------------------------------------------
    rt.register_hle("ThreadManForUser", 0xDB738F35u, [](Runtime &rt, AllegrexContext &c) {
        const std::uint64_t us = now_us();
        rt.memory().store32(c.gpr[4], static_cast<std::uint32_t>(us));
        rt.memory().store32(c.gpr[4] + 4, static_cast<std::uint32_t>(us >> 32));
        ret0(c);
    });
    rt.register_hle("ThreadManForUser", 0xBA6B92E2u, [](Runtime &rt, AllegrexContext &c) {
        const std::uint64_t us = c.gpr[4] | (static_cast<std::uint64_t>(c.gpr[5]) << 32);
        if (c.gpr[6]) rt.memory().store32(c.gpr[6], static_cast<std::uint32_t>(us / 1000000u));
        if (c.gpr[7]) rt.memory().store32(c.gpr[7], static_cast<std::uint32_t>(us % 1000000u));
        ret0(c);
    });

    // ---- hilos (por ahora cooperativos: no hay cambio de contexto real) -----
    rt.register_hle("ThreadManForUser", 0x446D8DE6u, [](Runtime &rt, AllegrexContext &c) {
        char name[32]{};
        for (int i = 0; i < 31; ++i) name[i] = static_cast<char>(rt.memory().load8(c.gpr[4] + i));
        const std::uint32_t uid = g_next_uid++;
        g_threads[uid] = {c.gpr[5], c.gpr[6], name};
        std::fprintf(stderr, "[hle] create thread '%s' uid=%u entry=0x%08X prio=%u\n",
                     name, uid, c.gpr[5], c.gpr[7]);
        ret0(c, uid);
    });
    rt.register_hle("ThreadManForUser", 0xF475845Du, [](Runtime &rt, AllegrexContext &c) {
        const std::uint32_t uid = c.gpr[4];
        const auto it = g_threads.find(uid);
        if (it != g_threads.end()) {
            // Bring-up: el hilo At3 decodifica en codigo guest y con el AOT a
            // -O0 consume ~50 s por slice. Como ATRAC3+ es silencio, se puede
            // omitir para llegar al primer frame sin 50 s por vuelta.
            if (std::getenv("PES6_SKIP_AT3") != nullptr &&
                it->second.entry == 0x088CADBCu) {
                std::fprintf(stderr, "[hle] At3 omitido (PES6_SKIP_AT3)\n");
                g_threads.erase(it);
                ret0(c);
                return;
            }
            if (g_pending_tail - g_pending_head >= kPendingMax) {
                ++g_pending_dropped;
                std::fprintf(stderr, "[hle] cola de hilos llena (16): se descarta uid=%u\n", uid);
            } else {
                g_pending[g_pending_tail % kPendingMax] = {uid, it->second.entry, c.gpr[5], c.gpr[6]};
                ++g_pending_tail;
            }
            std::fprintf(stderr, "[hle] start thread uid=%u entry=0x%08X\n", uid, it->second.entry);
        }
        ret0(c);
    });
    for (std::uint32_t nid : {0x278C0DF5u, 0xCEADEB47u, 0x68DA9E36u}) {
        rt.register_hle("ThreadManForUser", nid, [](Runtime &, AllegrexContext &c) { ret0(c); });
    }
    rt.register_hle("ThreadManForUser", 0xD6DA4BA1u, [](Runtime &, AllegrexContext &c) {
        // sceKernelCreateSema(name, attr, initCount, maxCount)
        const std::uint32_t uid = g_next_sema++;
        g_semas[uid].count = c.gpr[6];
        if (std::getenv("PES6_SYNC_LOG")) {
            std::fprintf(stderr, "[sync] create sema=%u count=%u hilo=%d\n", uid,
                         c.gpr[6], runtime_thread_uid());
        }
        ret0(c, uid);
    });
    rt.register_hle("ThreadManForUser", 0x55C20A00u, [](Runtime &, AllegrexContext &c) { ret0(c, g_next_uid++); });
    rt.register_hle("ThreadManForUser", 0x4E3A1105u, [](Runtime &rt, AllegrexContext &c) {
        const std::uint32_t id = c.gpr[4];
        // Semaforo inexistente: devolver error en vez de bloquear para siempre.
        if (g_semas.find(id) == g_semas.end()) {
            ret0(c, 0x800201A8u);  // SCE_KERNEL_ERROR_UNKNOWN_SEMID
            return;
        }
        auto &sema = g_semas[id];
        const std::uint32_t need = c.gpr[5] == 0u ? 1u : c.gpr[5];
        if (std::getenv("PES6_SYNC_LOG")) {
            std::fprintf(stderr, "[sync] wait sema=%u count=%u need=%u hilo=%d\n", id,
                         sema.count, need, runtime_thread_uid());
        }
        if (sema.count >= need) {
            sema.count -= need;
            ret0(c);
            return;
        }
        sema.waiters.push_back(static_cast<std::uint32_t>(runtime_thread_uid()));
        // a2 = puntero a timeout; por ahora espera indefinida.
        g_block = {true, false, id, 0u,
                   static_cast<std::uint32_t>(runtime_thread_uid())};
        rt.request_yield();
        ret0(c);
    });
    rt.register_hle("ThreadManForUser", 0x3F53E640u, [](Runtime &, AllegrexContext &c) {
        const std::uint32_t id = c.gpr[4];
        // Semaforo inexistente: devolver error en vez de bloquear para siempre.
        if (g_semas.find(id) == g_semas.end()) {
            ret0(c, 0x800201A8u);  // SCE_KERNEL_ERROR_UNKNOWN_SEMID
            return;
        }
        auto &sema = g_semas[id];
        if (std::getenv("PES6_SYNC_LOG")) {
            std::fprintf(stderr, "[sync] signal sema=%u waiters=%zu hilo=%d\n", id,
                         sema.waiters.size(), runtime_thread_uid());
        }
        if (!sema.waiters.empty()) {
            g_woken.push_back(sema.waiters.front());
            sema.waiters.pop_front();
        } else {
            ++sema.count;
        }
        ret0(c);
    });
    rt.register_hle("ThreadManForUser", 0x1FB15A32u, [](Runtime &, AllegrexContext &c) { ret0(c); });
    rt.register_hle("ThreadManForUser", 0x402FCF22u, [](Runtime &, AllegrexContext &c) { ret0(c); });
    for (std::uint32_t nid : {0xCEADEB47u, 0x68DA9E36u}) {
        rt.register_hle("ThreadManForUser", nid, [](Runtime &rt, AllegrexContext &c) {
            const std::uint64_t us = c.gpr[4];
            g_block = {true, true, 0u, now_us() + us, static_cast<std::uint32_t>(runtime_thread_uid())};
            rt.request_yield();
            ret0(c);
        });
    }

    // ---- mando -------------------------------------------------------------
    rt.register_hle("sceCtrl", 0x1F4011E6u, [](Runtime &, AllegrexContext &c) { ret0(c); });
    rt.register_hle("sceCtrl", 0x6A2774F3u, [](Runtime &, AllegrexContext &c) { ret0(c); });
    rt.register_hle("sceCtrl", 0x1F803938u, [](Runtime &rt, AllegrexContext &c) {
        const std::uint32_t dst = c.gpr[4];
        rt.memory().store32(dst, static_cast<std::uint32_t>(now_us() / 1000u));
        rt.memory().store32(dst + 4, g_buttons);
        rt.memory().store8(dst + 8, static_cast<std::uint8_t>(g_lx));
        rt.memory().store8(dst + 9, static_cast<std::uint8_t>(g_ly));
        ret0(c, 1u);
    });

    // ---- display -----------------------------------------------------------
    // sceDisplaySetFrameBuf(topaddr, bufferwidth, pixelformat, sync)
    rt.register_hle("sceDisplay", 0x289D82FEu, [](Runtime &, AllegrexContext &c) {
        if (std::getenv("PES6_GE_LOG")) {
            std::fprintf(stderr, "[display] SetFrameBuf addr=0x%08X stride=%u fmt=%u hilo=%d\n",
                         c.gpr[4], c.gpr[5], c.gpr[6], runtime_thread_uid());
        }
        g_framebuf = c.gpr[4];
        g_frame_pending = true;  // el host presenta en la siguiente vuelta
        g_framebuf_width = c.gpr[5];
        g_framebuf_format = c.gpr[6];
#ifdef PES6_HAVE_VULKAN
        pes6::ge::pes6_ge_set_framebuffer(c.gpr[4], c.gpr[5], c.gpr[6]);
#endif
        ret0(c);
    });  // SetFrameBuf
    rt.register_hle("sceDisplay", 0x0E20F177u, [](Runtime &, AllegrexContext &c) {
        g_display_mode = c.gpr[4];
        ret0(c);
    });  // SetMode
    // 0x984C27E7 WaitVblank, 0x9C6EAAD7 WaitVblankStart, 0x46F186C3
    // WaitVblankStartCB: las tres duermen hasta el siguiente borde.
    for (std::uint32_t nid : {0x984C27E7u, 0x9C6EAAD7u, 0x46F186C3u}) {
        rt.register_hle("sceDisplay", nid, [nid](Runtime &rt, AllegrexContext &c) {
            if (std::getenv("PES6_VBLANK_LOG")) {
                std::fprintf(stderr, "[vblank] nid=0x%08X ra=0x%08X sp=0x%08X hilo=%d\n", nid,
                             c.gpr[31], c.gpr[29], runtime_thread_uid());
            }
            g_block = {true, true, 0u, siguiente_vblank(),
                       static_cast<std::uint32_t>(runtime_thread_uid())};
            rt.request_yield();
            ret0(c);
        });
    }
    rt.register_hle("sceDisplay", 0x773DD3A3u, [](Runtime &, AllegrexContext &c) { ret0(c, 0u); });  // GetCurrentHcount
    // GetFrameBuf(topaddr*, bufferwidth*, pixelformat*, reserved*)
    rt.register_hle("sceDisplay", 0xEEDA2E54u, [](Runtime &rt, AllegrexContext &c) {
        if (c.gpr[4]) {
            rt.memory().store32(c.gpr[4], g_framebuf);
            rt.memory().store32(c.gpr[4] + 4u, g_framebuf_width);
            rt.memory().store32(c.gpr[4] + 8u, g_framebuf_format);
            rt.memory().store32(c.gpr[4] + 12u, 0u);
        }
        ret0(c);
    });
    rt.register_hle("sceDisplay", 0xDBA6C4C4u, [](Runtime &, AllegrexContext &c) { ret0(c, 60u); });  // GetFramePerSec

    // ---- ficheros ----------------------------------------------------------
    rt.register_hle("IoFileMgrForUser", 0x109F50BCu, [](Runtime &rt, AllegrexContext &c) {
        const int fd = abrir_archivo(rt, c.gpr[4], static_cast<int>(c.gpr[5]));
        ret0(c, static_cast<std::uint32_t>(fd));
    });
    rt.register_hle("IoFileMgrForUser", 0x810C4BC3u, [](Runtime &, AllegrexContext &c) {
        ret0(c, static_cast<std::uint32_t>(
                     cerrar_archivo(static_cast<int>(c.gpr[4]))));
    });
    rt.register_hle("IoFileMgrForUser", 0x6A638D83u, [](Runtime &rt, AllegrexContext &c) {
        const std::int64_t got = leer_archivo(
            rt, static_cast<int>(c.gpr[4]), c.gpr[5], c.gpr[6], c.gpr[31]);
        ret0(c, static_cast<std::uint32_t>(got));
    });
    rt.register_hle("IoFileMgrForUser", 0x42EC03ACu, [](Runtime &rt, AllegrexContext &c) {
        const auto it = g_files.find(static_cast<int>(c.gpr[4]));
        if (it == g_files.end()) { ret0(c, static_cast<std::uint32_t>(-1)); return; }
        const std::uint32_t len = c.gpr[6];
        const auto *src = rt.memory().raw_pointer(c.gpr[5], len);
        const std::size_t put = src ? std::fwrite(src, 1, len, it->second) : 0;
        ret0(c, static_cast<std::uint32_t>(put));
    });
    rt.register_hle("IoFileMgrForUser", 0x27EB27B8u, [](Runtime &, AllegrexContext &c) {
        const int whence = c.gpr[6] == 0 ? SEEK_SET : c.gpr[6] == 1 ? SEEK_CUR : SEEK_END;
        ret0(c, static_cast<std::uint32_t>(buscar_archivo(
                     static_cast<int>(c.gpr[4]),
                     static_cast<std::int32_t>(c.gpr[5]), whence)));
    });

    // Variantes asincronas: el juego las importa y puede usarlas para cargar
    // over.afs. Se completan de forma sincrona y el resultado queda para
    // WaitAsync/PollAsync. El registro AOT se dispara en leer_archivo(), igual
    // que en sceIoRead.
    rt.register_hle("IoFileMgrForUser", 0x89AA9906u, [](Runtime &rt, AllegrexContext &c) {
        const int fd = abrir_archivo(rt, c.gpr[4], static_cast<int>(c.gpr[5]));
        // sceIoOpenAsync completa con el descriptor como resultado.
        g_async_res[fd] = fd;
        ret0(c, static_cast<std::uint32_t>(fd));
    });
    rt.register_hle("IoFileMgrForUser", 0xA0B5A7C2u, [](Runtime &rt, AllegrexContext &c) {
        const int fd = static_cast<int>(c.gpr[4]);
        g_async_res[fd] = leer_archivo(rt, fd, c.gpr[5], c.gpr[6], c.gpr[31]);
        ret0(c);
    });
    rt.register_hle("IoFileMgrForUser", 0x71B19E77u, [](Runtime &, AllegrexContext &c) {
        const int fd = static_cast<int>(c.gpr[4]);
        const int whence = c.gpr[6] == 0 ? SEEK_SET : c.gpr[6] == 1 ? SEEK_CUR : SEEK_END;
        g_async_res[fd] = buscar_archivo(fd, static_cast<std::int32_t>(c.gpr[5]),
                                         whence);
        ret0(c);
    });
    rt.register_hle("IoFileMgrForUser", 0xFF5940B6u, [](Runtime &, AllegrexContext &c) {
        const int fd = static_cast<int>(c.gpr[4]);
        cerrar_archivo(fd);
        g_async_res[fd] = 0;
        ret0(c);
    });
    for (std::uint32_t nid : {0xE23EEC33u, 0x35DBD746u, 0x3251EA56u}) {
        rt.register_hle("IoFileMgrForUser", nid, [nid](Runtime &rt, AllegrexContext &c) {
            const int fd = static_cast<int>(c.gpr[4]);
            const auto it = g_async_res.find(fd);
            if (std::getenv("PES6_IO_LOG")) {
                std::fprintf(stderr, "[async] nid=%08X fd=%d res=%lld\n", nid, fd,
                             it != g_async_res.end() ? static_cast<long long>(it->second) : -1LL);
            }
            completar_async(rt, c.gpr[5], it != g_async_res.end() ? it->second : -1);
            // PollAsync devuelve 1 si ya termino; WaitAsync devuelve 0.
            ret0(c, nid == 0x3251EA56u ? 1u : 0u);
        });
    }
    rt.register_hle("IoFileMgrForUser", 0xACE946E8u, [](Runtime &rt, AllegrexContext &c) {
        rt.memory().zero(c.gpr[5], 104);  // SceIoStat
        ret0(c);
    });
    rt.register_hle("IoFileMgrForUser", 0x54F5FB11u, [](Runtime &, AllegrexContext &c) { ret0(c); });
    // ModuleMgr, sceUtility y sceMpeg viven en hle_extra.cpp y se registran al
    // final para sustituir estos stubs heredados.
    install_thread_extras(rt);
    pes6_install_extra_hle(rt);
    rt.register_hle("LoadExecForUser", 0x4AC57943u, [](Runtime &, AllegrexContext &c) { ret0(c); });
}

}  // namespace psprecomp

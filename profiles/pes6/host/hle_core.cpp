// HLE real del arranque de PES 6: memoria, tiempo, ctrl, display, io y
// primitivas de hilos. Sustituye los stubs generados para estos NID.
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <algorithm>
#include <cstring>
#include <deque>
#include <exception>
#include <set>
#include <map>
#include <string>
#include <vector>

#include "psprecomp/runtime.hpp"
#include "vfs.hpp"

#ifdef PES6_HAVE_VULKAN
#include "ge/ge_present.hpp"
#endif
#include "overlay_aot.hpp"
#include "hle_extra.hpp"
#include "hle_ram.hpp"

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
// Ficheros virtuales (mods de .afs): read/seek sin FILE* para bionic.
std::map<int, std::shared_ptr<VfsFile>> g_vfs;
std::set<int> g_devices;  // fds de dispositivos (umd0:, ...) sin fichero host
std::map<int, std::int64_t> g_async_res;
std::map<int, std::string> g_fd_path;

// El juego abre contenido de la UMD por sector ("disc0:/sce_lbn0x7f310_size0x4000",
// ver traza de PPSSPP) y obtiene los sectores con sceIoGetstat (st_private[0]).
// Tabla de la ISO ULES00476: nombre en assets/, sector inicial y tamano.
struct LbnArchivo { const char *nombre; std::uint32_t lba; std::uint64_t tam; };
constexpr LbnArchivo kLbnArchivos[] = {
    {"0_sound.afs", 0x55E60u, 0x14A50000u}, {"0_text.afs", 0x5A60u, 0x28200000u},
    {"e_text.afs", 0x80570u, 0x1938000u},   {"f_text.afs", 0x837E0u, 0x1938000u},
    {"g_text.afs", 0x86A50u, 0x1938000u},   {"i_text.afs", 0x89CC0u, 0x1938000u},
    {"j_text.afs", 0x8CF30u, 0x1958000u},   {"s_text.afs", 0x901E0u, 0x1938000u},
    {"over.afs", 0x7F300u, 0x938000u},      {"pes6.pmf", 0x93450u, 0xC55000u},
};
struct VentanaLbn { std::uint64_t base = 0, tam = 0; };
std::map<int, VentanaLbn> g_lbn_ventana;  // fd abierto por sector -> ventana en el fichero

struct OverlayIndexEntry {
    long offset = 0;
    std::uint32_t load = 0;
    std::uint32_t text = 0;
    std::uint32_t data = 0;
    std::string name;
};
std::map<int, std::vector<OverlayIndexEntry>> g_overlay_index;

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

// Identidad de un modulo de over.afs para el dispatcher por (overlay_id, pc).
struct OverlayInfo {
    std::string nombre;   // basename sin .ovl ("game", "bootset", ...)
    std::uint32_t load = 0;
    std::uint32_t text = 0;
    std::uint32_t data = 0;
    std::uint32_t bss = 0;   // reserva extra detras de los datos
};

bool ovl_log_habilitado() {
    static const bool activo = std::getenv("PES6_OVL_LOG") != nullptr;
    return activo;
}

// Los ids son estables durante la ejecucion y se asignan por nombre: dos
// lecturas o dos montajes del mismo modulo reutilizan la misma tabla AOT,
// mientras que dos modulos distintos que comparten ventana tienen ids
// distintos. Esa es la clave del dispatch por (overlay_id, pc).
std::map<std::string, int> g_overlay_id_por_nombre;
std::map<int, std::string> g_overlay_nombre_por_id;
std::set<int> g_overlay_aot_registrado;
std::set<int> g_overlay_copia_verificada;
std::map<int, std::uint32_t> g_overlay_base_registrado;
int g_next_overlay_id = 1;

int id_de_overlay(const std::string &nombre) {
    const auto found = g_overlay_id_por_nombre.find(nombre);
    if (found != g_overlay_id_por_nombre.end()) return found->second;
    const int id = g_next_overlay_id++;
    g_overlay_id_por_nombre[nombre] = id;
    g_overlay_nombre_por_id[id] = nombre;
    return id;
}

// Ventana de codigo del modulo en RAM: el cargador copia el fichero entero a
// load (cabecera de 0x80 B, texto y datos contiguos), asi que termina en
// load + 0x80 + text + data. No se incluye la bss: no contiene codigo.
std::uint32_t ventana_overlay(std::uint32_t text, std::uint32_t data) {
    const std::uint64_t total = 0x80ull + text + data;
    return total > 0x01000000ull ? 0x01000000u : static_cast<std::uint32_t>(total);
}

bool leer_cabecera_overlay(const std::uint8_t *hdr, OverlayInfo *info) {
    if (hdr == nullptr || std::memcmp(hdr, "MWo3", 4) != 0) return false;
    std::uint32_t load = 0, text = 0, data = 0, bss = 0;
    std::memcpy(&load, hdr + 0x08, 4);
    std::memcpy(&text, hdr + 0x0C, 4);
    std::memcpy(&data, hdr + 0x10, 4);
    std::memcpy(&bss, hdr + 0x14, 4);
    if (load < 0x08800000u || load >= 0x0A000000u) return false;
    if (text == 0u || text > 8u * 1024u * 1024u || data > 8u * 1024u * 1024u) return false;
    char nombre[0x41];
    std::memcpy(nombre, hdr + 0x20, 0x40);
    nombre[0x40] = '\0';
    const std::size_t n = std::strlen(nombre);
    if (n < 4u || std::strcmp(nombre + n - 4u, ".ovl") != 0) return false;
    info->nombre.assign(nombre, n - 4u);
    info->load = load;
    info->text = text;
    info->data = data;
    info->bss = bss;
    return true;
}

// Declara la ventana en el dispatcher del runtime y registra su corpus AOT una
// sola vez por id. `montar` activa el overlay; las lecturas de fichero solo
// pre-registran (el guest todavia no lo ha copiado a su direccion de carga).
bool procesar_modulo_overlay(Runtime &rt, const OverlayInfo &info, bool montar) {
    if (info.nombre.empty() || info.text == 0u) return false;
    const int id = id_de_overlay(info.nombre);
    pes6_note_overlay_module(info.nombre.c_str(), info.load, info.text, info.data);

    // Escape hatch de rendimiento: sin observador de montajes no habria
    // activacion, asi que se vuelve al registro global por PC de antes (con su
    // riesgo conocido de AOT obsoleto al recargar una ventana). Por defecto el
    // dispatch es por (overlay_id, pc).
    static const bool dispatch_por_overlay = [] {
        return std::getenv("PES6_NO_OVL_MOUNT_HOOK") == nullptr;
    }();
    if (!dispatch_por_overlay) {
        const bool ya_global = g_overlay_aot_registrado.count(id) != 0;
        bool ok_global = ya_global;
        if (!ya_global) {
            ok_global = registrar_overlay_aot(rt, info.nombre.c_str());
            if (ok_global) g_overlay_aot_registrado.insert(id);
        }
        if (ovl_log_habilitado() || !ok_global) {
            std::fprintf(stderr,
                         "[ovl] %s (global, sin dispatcher por id) %s load=0x%08X\n",
                         ok_global ? (ya_global ? "AOT (ya)" : "AOT") : "sin AOT",
                         info.nombre.c_str(), info.load);
        }
        return true;
    }

    const std::uint32_t ventana = ventana_overlay(info.text, info.data);
    if (!rt.register_overlay(id, info.load, ventana)) {
        std::fprintf(stderr, "[ovl] ventana invalida %s id=%d load=0x%08X size=0x%X\n",
                     info.nombre.c_str(), id, info.load, ventana);
        return false;
    }

    // Si el mismo id aparece con otra direccion de carga, register_overlay ha
    // vaciado su tabla: hay que volver a instalar el corpus.
    const auto base_previa = g_overlay_base_registrado.find(id);
    if (base_previa != g_overlay_base_registrado.end() && base_previa->second != info.load) {
        g_overlay_aot_registrado.erase(id);
    }
    g_overlay_base_registrado[id] = info.load;

    // Modulos de datos/heap (texto de 0x40 B): no tienen AOT ni deben dar error.
    const bool sin_codigo = info.text <= 0x40u;
    const bool ya = sin_codigo || g_overlay_aot_registrado.count(id) != 0;
    bool ok = ya;
    if (!ya) {
        // Registrar fuera del mapa global del EBOOT: las entradas van a la
        // tabla del overlay. Sin esto, recargar otra vez el mismo modulo en la
        // ventana dejaria vivo el AOT del modulo anterior.
        if (rt.begin_overlay_registration(id)) {
            ok = registrar_overlay_aot(rt, info.nombre.c_str());
            rt.end_overlay_registration();
            if (ok) g_overlay_aot_registrado.insert(id);
        }
    }
    if (ovl_log_habilitado() || !ok) {
        std::fprintf(stderr,
                     "[ovl] %s overlay=%d %s load=0x%08X text=0x%X data=0x%X "
                     "funcs=%zu ventana=0x%X\n",
                     ok ? (ya ? "AOT (ya)" : "AOT") : "sin AOT", id,
                     info.nombre.c_str(), info.load, info.text, info.data,
                     rt.overlay_function_count(id), ventana);
    }
    if (montar) {
        const int anterior = rt.overlay_id_at(info.load);
        if (!rt.activate_overlay(id)) return false;
        {
            if (anterior >= 0 && anterior != id) {
                const auto previo = g_overlay_nombre_por_id.find(anterior);
                std::fprintf(stderr,
                             "[ovl] desmonta overlay=%d %s (misma ventana 0x%08X)\n",
                             anterior,
                             previo != g_overlay_nombre_por_id.end()
                                 ? previo->second.c_str() : "?",
                             info.load);
            }
            std::fprintf(stderr,
                         "[ovl] monta overlay=%d %s base=0x%08X funcs=%zu\n",
                         id, info.nombre.c_str(), info.load,
                         rt.overlay_function_count(id));
            pes6_ram_overlay(id, info.nombre.c_str(), info.load, info.text,
                             info.data, info.bss, rt);
        }
    }
    return true;
}

bool procesar_cabecera_overlay(Runtime &rt, const std::uint8_t *hdr, bool montar,
                               OverlayInfo *salida = nullptr) {
    OverlayInfo info;
    if (!leer_cabecera_overlay(hdr, &info)) return false;
    if (salida != nullptr) *salida = info;
    return procesar_modulo_overlay(rt, info, montar);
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
            (void)procesar_cabecera_overlay(rt, dst + off, false);
        }
    }
}

// Verificacion de la copia del guest. El cargador propio copia el modulo a su
// area de imagen con memcpy (0x0897964C llamado desde 0x08879DF4) y despues,
// en 0x0887A17C, limpia la bss y sincroniza caches. No hace falta duplicar esa
// copia en el host; aqui solo se comprueba que los bytes que el guest dejo en
// la base coinciden con la cabecera/texto del buffer leido. Se acepta tanto el
// layout "cabecera en load" como "texto en load" (el offset exacto depende del
// cargador) para no inventar un formato.
struct CopiaPendiente {
    bool valido = false;
    int id = -1;
    std::uint32_t dst = 0;
    std::size_t n = 0;
    std::uint8_t bytes[32] = {};
};
CopiaPendiente g_copia_pendiente;

void preparar_verificacion_copia(Runtime &rt, std::uint32_t buffer,
                                 const OverlayInfo &info) {
    // La cabecera MWo3 ocupa 0x80 B en el fichero y el texto empieza justo
    // despues; se guardan las dos variantes.
    const auto *src = rt.memory().raw_pointer(buffer, 0x80u + sizeof(g_copia_pendiente.bytes));
    if (src == nullptr) return;
    g_copia_pendiente = {};
    g_copia_pendiente.valido = true;
    g_copia_pendiente.id = id_de_overlay(info.nombre);
    g_copia_pendiente.dst = info.load;
    g_copia_pendiente.n = sizeof(g_copia_pendiente.bytes);
    std::memcpy(g_copia_pendiente.bytes, src + 0x80u, sizeof(g_copia_pendiente.bytes));
    // La cabecera queda en el buffer original; se comprueba en el sitio.
    (void)rt;
}

void verificar_copia_guest(Runtime &rt, std::uint32_t base, bool con_snapshot) {
    if (g_overlay_copia_verificada.count(g_copia_pendiente.id) != 0) return;
    if (!con_snapshot || !g_copia_pendiente.valido || g_copia_pendiente.dst != base) return;
    const auto *dst = rt.memory().raw_pointer(base, g_copia_pendiente.n);
    if (dst == nullptr) return;
    const bool texto_ok =
        std::memcmp(dst, g_copia_pendiente.bytes, g_copia_pendiente.n) == 0;
    const auto *dst80 = rt.memory().raw_pointer(base + 0x80u, g_copia_pendiente.n);
    const bool texto80_ok =
        dst80 != nullptr && std::memcmp(dst80, g_copia_pendiente.bytes,
                                        g_copia_pendiente.n) == 0;
    const auto *hdr = rt.memory().raw_pointer(base, 0x80u);
    const bool cabecera_ok =
        hdr != nullptr && std::memcmp(hdr, "MWo3", 4) == 0;
    if (!texto_ok && !texto80_ok && !cabecera_ok) {
        if (ovl_log_habilitado()) {
            std::fprintf(stderr,
                         "[ovl] copia guest NO verificada overlay=%d base=0x%08X "
                         "(primeros bytes %02X %02X %02X %02X)\n",
                         g_copia_pendiente.id, base, dst[0], dst[1], dst[2], dst[3]);
        }
        return;
    }
    g_overlay_copia_verificada.insert(g_copia_pendiente.id);
    if (ovl_log_habilitado()) {
        const auto nombre = g_overlay_nombre_por_id.find(g_copia_pendiente.id);
        std::fprintf(stderr,
                     "[ovl] copia guest OK overlay=%d %s base=0x%08X (%s)\n",
                     g_copia_pendiente.id,
                     nombre != g_overlay_nombre_por_id.end()
                         ? nombre->second.c_str() : "?",
                     base, texto_ok ? "texto en load"
                                   : texto80_ok ? "texto en load+0x80"
                                                : "cabecera en load");
    }
    g_copia_pendiente.valido = false;
}

// Localiza un modulo del over.afs real por nombre (sin .ovl). Solo lo usa el
// autotest de montaje; el juego carga por indice, no por nombre.
bool buscar_modulo_overlay_afs(FILE *f, const std::string &nombre,
                               OverlayInfo *info, long *offset = nullptr) {
    if (f == nullptr || info == nullptr) return false;
    const long pos = std::ftell(f);
    unsigned char toc[0x24 * 8];
    if (std::fseek(f, 0, SEEK_SET) != 0 ||
        std::fread(toc, 1, sizeof(toc), f) != sizeof(toc)) {
        std::fseek(f, pos, SEEK_SET);
        return false;
    }
    bool encontrado = false;
    for (std::size_t i = 0; i < 0x24 && !encontrado; ++i) {
        std::uint32_t bloque = 0, nbloques = 0;
        std::memcpy(&bloque, toc + i * 8, 4);
        std::memcpy(&nbloques, toc + i * 8 + 4, 4);
        if (bloque == 0u || nbloques == 0u) continue;
        if (std::fseek(f, static_cast<long>(bloque) * 0x800L, SEEK_SET) != 0) continue;
        unsigned char hdr[0x80];
        if (std::fread(hdr, 1, sizeof(hdr), f) != sizeof(hdr)) continue;
        OverlayInfo candidato;
        if (!leer_cabecera_overlay(hdr, &candidato)) continue;
        if (candidato.nombre == nombre) {
            *info = candidato;
            if (offset != nullptr) *offset = static_cast<long>(bloque) * 0x800L;
            encontrado = true;
        }
    }
    std::fseek(f, pos, SEEK_SET);
    return encontrado;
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

// El vblank es una rejilla fija (epoca + n*T), como en la consola: todos los
// hilos que esperan en el mismo frame despiertan en el MISMO borde, y GetVcount
// devuelve el numero de ese borde. El juego decide con el (GetVcount tras el
// WaitVblank: si solo paso un vblank desde el frame anterior espera otro) si va a
// 60 o a 30 FPS, asi que ambos deben salir de la misma rejilla.
std::uint64_t g_vblank_epoch_us = 0;
std::uint64_t vblank_epoca(std::uint64_t now) {
    if (g_vblank_epoch_us == 0) g_vblank_epoch_us = now;
    return g_vblank_epoch_us;
}
std::uint64_t vblank_actual(std::uint64_t now) {
    return (now - vblank_epoca(now)) / kFrameUs;
}
std::uint64_t siguiente_vblank() {
    const std::uint64_t now = now_us();
    g_frame_next_us = vblank_epoca(now) + (vblank_actual(now) + 1u) * kFrameUs;
    return g_frame_next_us;
}
struct ThreadInfo {
    std::uint32_t entry;
    std::uint32_t arg;
    std::string name;
    std::uint32_t pila = 0;  // a3 de sceKernelCreateThread
};
std::map<std::uint32_t, ThreadInfo> g_threads;
std::map<std::uint32_t, std::uint32_t> g_thread_priority;
// Fin de hilos: sceKernelWaitThreadEnd bloquea hasta que el hilo termina.
std::set<std::uint32_t> g_thread_started;
std::set<std::uint32_t> g_thread_done;
std::map<std::uint32_t, std::vector<std::uint32_t>> g_thread_end_waiters;
std::set<std::uint32_t> g_deleted_threads;
void thread_finish(std::uint32_t uid) {
    g_thread_started.erase(uid);
    g_thread_done.insert(uid);
    auto it = g_thread_end_waiters.find(uid);
    if (it == g_thread_end_waiters.end()) return;
    for (std::uint32_t w : it->second) g_woken.push_back(w);
    g_thread_end_waiters.erase(it);
}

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

struct CallbackState {
    std::uint32_t function = 0;
    std::uint32_t arg = 0;
    std::vector<std::uint32_t> pending;  // notificaciones (arg2) por entregar
};
std::map<std::uint32_t, CallbackState> g_callbacks;
std::uint32_t g_umd_callback = 0;  // uid del callback UMD registrado
constexpr std::uint32_t kUmdReady = 0x32u;  // PRESENT|INITED|READY
std::uint32_t g_next_callback = 0x4200u;
struct AlarmState { std::uint32_t handler = 0; std::uint32_t arg = 0; std::uint32_t delay = 0; std::uint64_t due = 0; };
std::map<std::uint32_t, AlarmState> g_alarms;
std::uint32_t g_next_alarm = 0x4400u;
// Cola de hilos arrancados: el boot crea y arranca varios seguidos, asi que una
// sola ranura perdia todos menos el ultimo.
constexpr std::size_t kPendingMax = 16;
// sceKernelStartThread COPIA argp (arglen bytes) a la pila del hilo nuevo: el
// juego suele pasar un puntero a una variable local que ya no vale cuando el
// hilo arranca (At3 Sound Thread leia 0($a1) = 0 y caia en 0x10($zero)).
constexpr std::uint32_t kArgMax = 256;
struct PendingThread {
    std::uint32_t uid = 0, entry = 0, arglen = 0, argp = 0;
    std::uint32_t pila = 0;   // tamano pedido en sceKernelCreateThread
    char nombre[32] = {};
    std::uint8_t args[kArgMax] = {};
};
std::uint8_t g_last_args[kArgMax] = {};
std::uint32_t g_last_args_len = 0;
std::uint32_t g_last_pila = 0;
char g_last_nombre[32] = {};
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


// Respaldo: si alguien espera el fin de un hilo durante ~4 s emulados sin que
// el hilo termine (p. ej. duerme y nadie lo despierta), se le despierta.
// Nombre de objeto del kernel: se trunca en vez de lanzar si no termina en NUL.
std::string safe_name(Runtime &rt, std::uint32_t address, std::size_t max_length = 32) {
    std::string out;
    if (address == 0u) return out;
    for (std::size_t i = 0; i < max_length; ++i) {
        const char ch = static_cast<char>(rt.memory().load8(address + static_cast<std::uint32_t>(i)));
        if (ch == '\0') break;
        out.push_back(ch);
    }
    return out;
}
std::uint64_t g_espera_desde = 0;
void wake_threads_being_waited() {
    std::uint64_t &desde = g_espera_desde;
    if (g_thread_end_waiters.empty()) { desde = 0; return; }
    const std::uint64_t now = now_us();
    if (desde == 0) { desde = now; return; }
    if (now - desde < 4000000u) return;
    for (const auto &[target, waiters] : g_thread_end_waiters) {
        std::fprintf(stderr, "[alarm] respaldo: despertando hilo %u\n", target);
        g_woken.push_back(target);
    }
    desde = now;
}

// Dispara las alarmas vencidas (sceKernelSetAlarm); el handler devuelve el
// nuevo retardo en us (0 = no repetir).
void fire_alarms(Runtime &rt, AllegrexContext &caller) {
    wake_threads_being_waited();
    static bool busy = false;
    if (busy || g_alarms.empty()) return;
    busy = true;
    const std::uint64_t now = now_us();
    std::vector<std::uint32_t> due;
    for (const auto &[uid, a] : g_alarms)
        if (a.due <= now && a.handler && rt.has_function(a.handler)) due.push_back(uid);
    for (const std::uint32_t uid : due) {
        const auto it = g_alarms.find(uid);
        if (it == g_alarms.end()) continue;
        AllegrexContext ctx{};
        ctx.pc = it->second.handler;
        ctx.gpr[4] = it->second.arg;
        ctx.gpr[28] = caller.gpr[28];
        ctx.gpr[29] = (caller.gpr[29] - 0x800u) & ~0xFu;
        static unsigned fired = 0;
        if (fired++ < 5) std::fprintf(stderr, "[alarm] disparo #%u handler=0x%08X\n", fired, it->second.handler);
        (void)rt.invoke_isolated_aot(it->second.handler, ctx);
        if (fired <= 5)
            std::fprintf(stderr, "[alarm] AC8=0x%X thread2=%u\n", rt.memory().load32(0x08A28AC8u),
                         rt.memory().load32(0x08A2A244u));
        std::uint32_t next = ctx.gpr[2];
        // Un HLE dentro del handler puede cortar la ejecucion antes del retorno
        // (v0 basura): un valor absurdo se trata como "repetir con el mismo retardo".
        if (next >= 0x01000000u) next = it->second.delay;
        if (fired <= 5) std::fprintf(stderr, "[alarm] ret=0x%X\n", next);
        const auto it2 = g_alarms.find(uid);
        if (it2 == g_alarms.end()) continue;
        if (next == 0u) g_alarms.erase(it2);
        else it2->second.due = now_us() + next;
    }
    busy = false;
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
    // "disc0:/sce_lbn0xLBA_size0xTAM": lectura de TAM bytes desde el sector LBA.
    VentanaLbn ventana;
    std::string host;
    {
        const auto pos = path.find("sce_lbn0x");
        unsigned long lba = 0, tam = 0;
        if (pos != std::string::npos &&
            std::sscanf(path.c_str() + pos, "sce_lbn0x%lx_size0x%lx", &lba, &tam) == 2) {
            for (const auto &a : kLbnArchivos) {
                if (lba >= a.lba && lba < a.lba + (a.tam + 2047u) / 2048u) {
                    host = std::string("assets/") + a.nombre;
                    ventana.base = static_cast<std::uint64_t>(lba - a.lba) * 2048u;
                    ventana.tam = tam;
                    break;
                }
            }
            if (host.empty()) {
                std::fprintf(stderr, "[hle] open sector FAIL '%s' (LBA fuera de los ficheros conocidos)\n",
                             path.c_str());
                return -1;
            }
        }
    }
    if (host.empty()) host = translate(path);
    const char *mode = (flags & 3) == 1 ? "rb" : (flags & 3) == 2 ? "wb" : "rb+";
    // Solo lectura: pasa por el VFS de mods (0_text.afs, 0_sound.afs...).
    std::shared_ptr<VfsFile> vf;
    FILE *f = nullptr;
    if (std::strcmp(mode, "rb") == 0) vf = vfs_open_readonly(host);
    if (!vf) {
        f = std::fopen(host.c_str(), mode);
        if (f == nullptr) {
            std::fprintf(stderr, "[hle] open FAIL '%s' -> %s (flags %d)\n",
                         path.c_str(), host.c_str(), flags);
            return -1;
        }
    }
    const int fd = g_next_fd++;
    if (vf) g_vfs[fd] = std::move(vf);
    else g_files[fd] = f;
    g_fd_path[fd] = path;
    if (ventana.tam != 0u) {
        g_lbn_ventana[fd] = ventana;
        if (vf == nullptr && f != nullptr) std::fseek(f, static_cast<long>(ventana.base), SEEK_SET);
        else if (g_vfs.count(fd) != 0) g_vfs[fd]->seek(static_cast<std::int64_t>(ventana.base), SEEK_SET);
    }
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
    const auto vit = g_vfs.find(fd);
    if (it == g_files.end() && vit == g_vfs.end()) return -1;
    auto *dst = rt.memory().raw_pointer(dst_addr, len);
    if (dst == nullptr) return -1;
    if (const auto lw = g_lbn_ventana.find(fd); lw != g_lbn_ventana.end()) {
        const std::uint64_t pos = vit != g_vfs.end() ? vit->second->tell()
                                                     : static_cast<std::uint64_t>(std::ftell(it->second));
        const std::uint64_t fin_v = lw->second.base + lw->second.tam;
        const std::uint64_t resto = pos < fin_v ? fin_v - pos : 0u;
        if (len > resto) len = static_cast<std::uint32_t>(resto);
    }
    long inicio = 0;
    std::size_t got = 0;
    if (vit != g_vfs.end()) {
        inicio = static_cast<long>(vit->second->tell());
        const std::int64_t r = vit->second->read(dst, len);
        if (r < 0) return -1;
        got = static_cast<std::size_t>(r);
    } else {
        inicio = std::ftell(it->second);
        got = std::fread(dst, 1, len, it->second);
    }
    const long fin = inicio + static_cast<long>(got);
    bool por_indice = false;
    const auto oi = g_overlay_index.find(fd);
    if (oi != g_overlay_index.end() && got != 0u) {
        for (const auto &e : oi->second) {
            // El loader puede leer la cabecera entera o empezar en +0x80;
            // cualquier lectura que solape la cabecera MWo3 vale. La lectura
            // pre-registra el AOT en la tabla del overlay, pero no lo activa:
            // la activacion ocurre al montar (hooks del gestor del juego).
            if (inicio < e.offset + 0x100 && fin > e.offset) {
                OverlayInfo info;
                info.nombre = e.name;
                info.load = e.load;
                info.text = e.text;
                info.data = e.data;
                (void)procesar_modulo_overlay(rt, info, false);
                if (ovl_log_habilitado()) {
                    std::fprintf(stderr,
                                 "[ovl] lectura %s load=0x%08X off=0x%lX ra=0x%08X\n",
                                 e.name.c_str(), e.load, e.offset, caller_ra);
                }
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
    // Solo over.afs contiene modulos MWo3: no escanear cada lectura de otros ficheros.
    const auto ruta = g_fd_path.find(fd);
    const bool es_over = ruta != g_fd_path.end() && ruta->second.size() >= 8u &&
                         ruta->second.compare(ruta->second.size() - 8u, 8u, "over.afs") == 0;
    if (got && !por_indice && es_over) registrar_overlay_desde_lectura(rt, dst, got);
    return static_cast<std::int64_t>(got);
}

std::int64_t buscar_archivo(int fd, std::int32_t off, int whence) {
    if (const auto lw = g_lbn_ventana.find(fd); lw != g_lbn_ventana.end()) {
        const auto vw = g_vfs.find(fd);
        const auto fw = g_files.find(fd);
        const std::int64_t base = static_cast<std::int64_t>(lw->second.base);
        std::int64_t destino = whence == SEEK_SET ? base + off
                             : whence == SEEK_END ? base + static_cast<std::int64_t>(lw->second.tam) + off
                             : -1;
        if (vw != g_vfs.end()) {
            if (destino < 0) destino = static_cast<std::int64_t>(vw->second->tell()) + off;
            return vw->second->seek(destino, SEEK_SET) - base;
        }
        if (fw == g_files.end()) return -1;
        if (destino < 0) destino = std::ftell(fw->second) + off;
        std::fseek(fw->second, static_cast<long>(destino), SEEK_SET);
        return std::ftell(fw->second) - base;
    }
    const auto vit = g_vfs.find(fd);
    if (vit != g_vfs.end()) {
        const std::int64_t pos = vit->second->seek(off, whence);
        if (std::getenv("PES6_IO_LOG")) {
            std::fprintf(stderr, "[io] seek(vfs) fd=%d off=%d whence=%d -> %lld\n",
                         fd, off, whence, static_cast<long long>(pos));
        }
        return pos;
    }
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
    g_vfs.erase(fd);
    g_fd_path.erase(fd);
    g_devices.erase(fd);
    g_lbn_ventana.erase(fd);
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

// ---- mapa de RAM en vivo (docs/MEMORIA.md) ------------------------------
// Se guarda solo lo que el host decide (heap, pilas, overlays y
// framebuffers); el resto del mapa es fijo y lo describe tools/mapa_ram.py.
struct BloqueRam {
    std::string nombre;
    std::uint32_t tipo = 0, addr = 0, tam = 0;
};
std::map<std::uint32_t, BloqueRam> g_ram_bloques;

struct OverlayRam {
    std::string nombre;
    std::uint32_t load = 0, text = 0, data = 0, bss = 0;
    std::uint64_t hash = 0;
    bool con_base = false;
    bool montado = true;
};
std::map<int, OverlayRam> g_ram_overlays;

struct FbRam { std::uint32_t stride = 0, fmt = 0; std::uint64_t veces = 0; };
std::map<std::uint32_t, FbRam> g_ram_fbs;

// Zona de pilas: justo encima del heap del host, bajo k0/k1 y la pila
// principal (0x09FF0000-0x0A000000). Antes se repartian 8 ranuras fijas de
// 128 KB y la ultima se salia 64 KB por debajo del suelo.
constexpr std::uint32_t kPilasBase = 0x09F00000u;
constexpr std::uint32_t kPilasFin = 0x09FF0000u;
constexpr std::uint32_t kPilaMin = 0x1000u;
struct PilaRam {
    std::string nombre;
    std::uint32_t uid = 0, base = 0, tam = 0;
};
std::map<std::uint32_t, PilaRam> g_ram_pilas;        // base -> pila
std::map<std::uint32_t, std::uint32_t> g_ram_huecos;  // base -> tamano
bool g_ram_pilas_init = false;
std::uint64_t g_ram_pila_fallos = 0;

void ram_pilas_iniciar() {
    if (g_ram_pilas_init) return;
    g_ram_pilas_init = true;
    g_ram_huecos[kPilasBase] = kPilasFin - kPilasBase;
}

std::uint64_t ram_hash(const std::uint8_t *p, std::size_t n) {
    std::uint64_t h = 1469598103934665603ull;
    for (std::size_t i = 0; i < n; ++i) {
        h ^= p[i];
        h *= 1099511628211ull;
    }
    return h == 0u ? 1u : h;
}

bool ram_pila_asignar_impl(std::uint32_t uid, const char *nombre,
                           std::uint32_t pedido, std::uint32_t *base,
                           std::uint32_t *tam) {
    ram_pilas_iniciar();
    if (base == nullptr || tam == nullptr) return false;
    *base = 0;
    *tam = 0;
    std::uint32_t size = pedido != 0u ? pedido : kPilaMin;
    if (size < kPilaMin) size = kPilaMin;
    size = (size + 0xFFu) & ~0xFFu;
    if (size >= kPilasFin - kPilasBase) return false;
    // First-fit desde el hueco mas alto, como el reparto anterior.
    for (auto it = g_ram_huecos.rbegin(); it != g_ram_huecos.rend(); ++it) {
        if (it->second < size) continue;
        const std::uint32_t inicio = it->first;
        const std::uint32_t total = it->second;
        const std::uint32_t sobra = total - size;
        const std::uint32_t b = inicio + sobra;
        g_ram_huecos.erase(std::next(it).base());
        if (sobra < kPilaMin) {
            *base = inicio;
            *tam = total;
        } else {
            g_ram_huecos[inicio] = sobra;
            *base = b;
            *tam = size;
        }
        g_ram_pilas[*base] = {nombre != nullptr ? nombre : "?", uid, *base, *tam};
        return true;
    }
    ++g_ram_pila_fallos;
    return false;
}

bool ram_pila_cabe_impl(std::uint32_t pedido) {
    ram_pilas_iniciar();
    std::uint32_t size = pedido != 0u ? pedido : kPilaMin;
    if (size < kPilaMin) size = kPilaMin;
    size = (size + 0xFFu) & ~0xFFu;
    for (const auto &kv : g_ram_huecos) {
        if (kv.second >= size) return true;
    }
    return false;
}

void ram_pila_liberar_impl(std::uint32_t uid) {
    for (auto it = g_ram_pilas.begin(); it != g_ram_pilas.end(); ++it) {
        if (it->second.uid != uid) continue;
        std::uint32_t b = it->second.base;
        std::uint32_t t = it->second.tam;
        g_ram_pilas.erase(it);
        // Une con los huecos contiguos (anterior y siguiente).
        auto sig = g_ram_huecos.lower_bound(b);
        const bool une_sig = sig != g_ram_huecos.end() && b + t == sig->first;
        const std::uint32_t tam_sig = une_sig ? sig->second : 0u;
        auto ant = sig == g_ram_huecos.begin() ? g_ram_huecos.end() : std::prev(sig);
        const bool une_ant = ant != g_ram_huecos.end() && ant->first + ant->second == b;
        const std::uint32_t base_ant = une_ant ? ant->first : 0u;
        const std::uint32_t tam_ant = une_ant ? ant->second : 0u;
        if (une_sig) g_ram_huecos.erase(sig);
        if (une_ant) g_ram_huecos.erase(ant);
        if (une_ant) {
            b = base_ant;
            t += tam_ant;
        }
        t += tam_sig;
        g_ram_huecos[b] = t;
        return;
    }
}

std::uint64_t ram_rss_kb() {
    std::FILE *f = std::fopen("/proc/self/statm", "r");
    if (f == nullptr) return 0u;
    unsigned long total = 0, res = 0;
    const int n = std::fscanf(f, "%lu %lu", &total, &res);
    std::fclose(f);
    (void)total;
    return n == 2 ? static_cast<std::uint64_t>(res) * 4u : 0u;
}

}  // namespace

static bool pes6_procesar_cabecera_ram(Runtime &rt, std::uint32_t addr,
                                       bool montar,
                                       OverlayInfo *salida = nullptr) {
    auto *hdr = rt.memory().raw_pointer(addr, 0x80u);
    if (hdr == nullptr) return false;
    return procesar_cabecera_overlay(rt, hdr, montar, salida);
}

// Puntos de montaje del gestor propio del juego:
//   0x08879D74: a1 (gpr[5]) = buffer con la imagen MWo3 (antes de copiarla).
//   0x0887A17C: a0 (gpr[4]) = base del area ya copiada; el hook entra justo
//               antes de que el guest limpie la bss y sincronice caches.
//   0x0887A040: descriptor; [a0+0x44] = puntero a la imagen.
void pes6_hook_overlay_mount(Runtime &rt, AllegrexContext &ctx,
                             std::uint32_t pc) {
    if (std::getenv("PES6_OVL_LOG") != nullptr &&
        (pc == 0x08879D74u || pc == 0x0887A17Cu || pc == 0x0887A040u)) {
        std::fprintf(stderr, "[ovl] hook pc=0x%08X a0=0x%08X a1=0x%08X\n", pc,
                     ctx.gpr[4], ctx.gpr[5]);
    }
    switch (pc) {
    case 0x08879D74u: {
        OverlayInfo info;
        if (pes6_procesar_cabecera_ram(rt, ctx.gpr[5], true, &info)) {
            // El guest copia este buffer a la direccion de carga dentro de la
            // propia funcion; se guarda el prefijo del texto para comprobar la
            // copia cuando llegue 0x0887A17C.
            preparar_verificacion_copia(rt, ctx.gpr[5], info);
        }
        break;
    }
    case 0x0887A17Cu: {
        const std::uint32_t base = ctx.gpr[4];
        if (g_copia_pendiente.valido && g_copia_pendiente.dst == base) {
            // Mismo modulo instalado desde buffer: ya se registro/activo en
            // 0x08879D74; aqui solo se verifica la copia y se reafirma la
            // activacion (idempotente).
            verificar_copia_guest(rt, base, true);
            (void)rt.activate_overlay(g_copia_pendiente.id);
        } else {
            // Layout alternativo: la base apunta a la cabecera MWo3.
            (void)pes6_procesar_cabecera_ram(rt, base, true);
        }
        break;
    }
    case 0x0887A040u: {
        const std::uint32_t desc = ctx.gpr[4];
        if (desc != 0u) {
            const std::uint32_t img = rt.memory().load32(desc + 0x44u);
            OverlayInfo info;
            if (pes6_procesar_cabecera_ram(rt, img, true, &info)) {
                preparar_verificacion_copia(rt, img, info);
            }
        }
        break;
    }
    default:
        break;
    }
}

// Autotest de montaje/dispatch con el over.afs y el corpus AOT reales.
// Se ejecuta con PES6_OVL_SELFTEST=<modulo>[,<modulo2>] y no arranca el juego.
// Sirve para comprobar sin depender de que el guion llegue a esa escena:
//   1) registro/activacion por overlay_id,
//   2) que dos modulos en la misma ventana resuelven por el activo,
//   3) que un PC exclusivo del modulo anterior NO resuelve tras recargar,
//   4) que el EBOOT sigue resolviendo igual.
bool pes6_overlay_selftest(Runtime &rt) {
    const char *lista_env = std::getenv("PES6_OVL_SELFTEST");
    if (lista_env == nullptr || *lista_env == '\0') return true;

    std::vector<std::string> nombres;
    std::string lista(lista_env);
    std::size_t inicio = 0;
    while (inicio <= lista.size()) {
        const std::size_t coma = lista.find(',', inicio);
        std::string nombre = lista.substr(
            inicio, coma == std::string::npos ? std::string::npos : coma - inicio);
        while (!nombre.empty() && (nombre.front() == ' ' || nombre.front() == '\t')) nombre.erase(nombre.begin());
        while (!nombre.empty() && (nombre.back() == ' ' || nombre.back() == '\t')) nombre.pop_back();
        if (nombre.size() > 4u && nombre.compare(nombre.size() - 4u, 4u, ".ovl") == 0)
            nombre.erase(nombre.size() - 4u);
        if (!nombre.empty()) nombres.push_back(nombre);
        if (coma == std::string::npos) break;
        inicio = coma + 1u;
    }
    // "1" o una lista vacia: pareja por defecto que comparte ventana
    // (0x08D4E800) y tiene 129 PCs en comun, ideal para la prueba de recarga.
    if (nombres.empty() || (nombres.size() == 1u && nombres[0] == "1")) {
        nombres = {"select", "defaultdataset"};
    }

    const bool eboot_antes = rt.has_function(0x08804000u);
    FILE *f = std::fopen("assets/pes6_over.afs", "rb");
    if (f == nullptr) f = std::fopen("assets/over.afs", "rb");
    if (f == nullptr) {
        std::fprintf(stderr, "[ovl-selftest] falta assets/pes6_over.afs\n");
        return false;
    }

    bool ok = true;
    struct Montado { int id; OverlayInfo info; };
    std::vector<Montado> montados;
    for (const std::string &nombre : nombres) {
        OverlayInfo info;
        if (!buscar_modulo_overlay_afs(f, nombre, &info)) {
            std::fprintf(stderr, "[ovl-selftest] no encontrado en over.afs: %s\n",
                         nombre.c_str());
            ok = false;
            continue;
        }
        if (!procesar_modulo_overlay(rt, info, true)) {
            std::fprintf(stderr, "[ovl-selftest] fallo al montar %s\n", nombre.c_str());
            ok = false;
            continue;
        }
        const int id = id_de_overlay(info.nombre);
        const std::uint32_t ventana = ventana_overlay(info.text, info.data);
        const auto fn = rt.lookup_overlay(id, info.load);
        std::fprintf(stderr,
                     "[ovl-selftest] monta %s id=%d base=0x%08X text=0x%X data=0x%X "
                     "ventana=0x%X funcs=%zu activo=%d owner=%d resol_load=%p\n",
                     info.nombre.c_str(), id, info.load, info.text, info.data,
                     ventana, rt.overlay_function_count(id), rt.overlay_active(id),
                     rt.overlay_id_at(info.load),
                     reinterpret_cast<const void *>(fn));
        montados.push_back({id, info});
    }
    std::fclose(f);

    const bool eboot_despues = rt.has_function(0x08804000u);
    if (eboot_antes && !eboot_despues) {
        std::fprintf(stderr,
                     "[ovl-selftest] FALLO: el EBOOT dejo de resolver 0x08804000\n");
        ok = false;
    } else {
        std::fprintf(stderr,
                     "[ovl-selftest] EBOOT 0x08804000 antes=%d despues=%d (sin cambios)\n",
                     eboot_antes ? 1 : 0, eboot_despues ? 1 : 0);
    }

    if (montados.size() >= 2u) {
        const int id_a = montados[0].id;
        const int id_b = montados[1].id;
        const OverlayInfo &info_a = montados[0].info;
        const OverlayInfo &info_b = montados[1].info;
        if (info_a.load != info_b.load) {
            std::fprintf(stderr,
                         "[ovl-selftest] aviso: %s (0x%08X) y %s (0x%08X) no "
                         "comparten ventana; no aplica la prueba de recarga\n",
                         info_a.nombre.c_str(), info_a.load,
                         info_b.nombre.c_str(), info_b.load);
        } else {
            const int owner = rt.overlay_id_at(info_a.load);
            std::fprintf(stderr,
                         "[ovl-selftest] ventana 0x%08X: owner=%d (esperado %d)\n",
                         info_a.load, owner, id_b);
            if (owner != id_b) ok = false;

            std::uint32_t comun = 0;
            if (rt.overlay_common_pc(id_a, id_b, &comun)) {
                const auto fa = rt.resolve_function(comun);
                const auto fb = rt.lookup_overlay(id_b, comun);
                const auto fa_prev = rt.lookup_overlay(id_a, comun);
                std::fprintf(stderr,
                             "[ovl-selftest] PC comun 0x%08X: anterior=%p "
                             "activo=%p dispatcher=%p\n",
                             comun, reinterpret_cast<const void *>(fa_prev),
                             reinterpret_cast<const void *>(fb),
                             reinterpret_cast<const void *>(fa));
                if (fb == nullptr || fa != fb || fa == fa_prev) {
                    std::fprintf(stderr,
                                 "[ovl-selftest] FALLO: el dispatcher no usa el "
                                 "AOT del overlay activo\n");
                    ok = false;
                } else {
                    std::fprintf(stderr,
                                 "[ovl-selftest] OK: el dispatcher usa el AOT "
                                 "del overlay activo, no el anterior\n");
                }
            } else {
                std::fprintf(stderr,
                             "[ovl-selftest] aviso: %s y %s no tienen PCs "
                             "comunes\n",
                             info_a.nombre.c_str(), info_b.nombre.c_str());
            }

            std::uint32_t exclusivo = 0;
            if (rt.overlay_unique_pc(id_a, id_b, &exclusivo)) {
                const auto resuelto = rt.resolve_function(exclusivo);
                std::fprintf(stderr,
                             "[ovl-selftest] PC solo del anterior 0x%08X: "
                             "dispatcher=%p\n",
                             exclusivo, reinterpret_cast<const void *>(resuelto));
                if (resuelto != nullptr) {
                    std::fprintf(stderr,
                                 "[ovl-selftest] FALLO: un PC exclusivo del "
                                 "modulo anterior sigue resolviendo\n");
                    ok = false;
                } else {
                    std::fprintf(stderr,
                                 "[ovl-selftest] OK: no se ejecuta el AOT del "
                                 "modulo anterior en la ventana recargada\n");
                }
            }

            rt.deactivate_overlay(id_b);
            const int owner_tras = rt.overlay_id_at(info_a.load);
            std::fprintf(stderr,
                         "[ovl-selftest] deactivate(%d): owner=0x%08X -> %d\n",
                         id_b, info_a.load, owner_tras);
            if (owner_tras != -1) ok = false;
            rt.activate_overlay(id_b);  // dejar el estado del test consistente
        }
    }

    std::fprintf(stderr, "[ovl-selftest] resultado: %s\n", ok ? "OK" : "FALLO");
    return ok;
}

// Ejecuta el cargador propio del juego (0x08879D74) con un modulo real
// preparado en un buffer del guest. Sirve para comprobar de forma empirica:
//   - que es el guest quien copia (no hay que duplicarlo en el host),
//   - donde deja la cabecera MWo3, el texto y la bss,
//   - que 0x0887A17C limpia la bss correcta.
// Se invoca con PES6_OVL_LOADER_PROBE=<modulo> (por defecto bootset) desde el
// pre-despacho, cuando el gestor del juego ya inicializo su tabla, y detiene
// la ejecucion. No forma parte del flujo normal del juego.
bool pes6_overlay_loader_probe(Runtime &rt, std::uint32_t gp) {
    const char *env = std::getenv("PES6_OVL_LOADER_PROBE");
    if (env == nullptr || *env == '\0') return true;
    std::string nombre(env);
    if (nombre == "1") nombre = "bootset";
    if (nombre.size() > 4u && nombre.compare(nombre.size() - 4u, 4u, ".ovl") == 0)
        nombre.erase(nombre.size() - 4u);

    FILE *f = std::fopen("assets/pes6_over.afs", "rb");
    if (f == nullptr) f = std::fopen("assets/over.afs", "rb");
    if (f == nullptr) {
        std::fprintf(stderr, "[ovl-probe] falta assets/pes6_over.afs\n");
        return false;
    }
    OverlayInfo info;
    long offset = 0;
    if (!buscar_modulo_overlay_afs(f, nombre, &info, &offset)) {
        std::fprintf(stderr, "[ovl-probe] modulo no encontrado: %s\n", nombre.c_str());
        std::fclose(f);
        return false;
    }

    constexpr std::uint32_t kStageSize = 0x40000u;
    // Buffer de prueba por encima del heap HLE actual, para no pisar bloques
    // del juego. El cargador guest solo lee de aqui durante la prueba.
    const std::uint32_t kStage = (g_heap_next + 0xFFFFu) & ~0xFFFFu;
    if (kStage + kStageSize > kHeapEnd) {
        std::fprintf(stderr, "[ovl-probe] sin hueco para el buffer de prueba\n");
        return false;
    }
    const std::size_t bytes = 0x80u + info.text + info.data + 0x40u;
    std::vector<std::uint8_t> raw(bytes);
    std::fseek(f, offset, SEEK_SET);
    const std::size_t got = std::fread(raw.data(), 1, bytes, f);
    std::fclose(f);
    if (got != bytes) {
        std::fprintf(stderr, "[ovl-probe] lectura corta de %s (%zu/%zu)\n",
                     nombre.c_str(), got, bytes);
        return false;
    }
    if (!rt.memory().contains(kStage, kStageSize)) {
        std::fprintf(stderr, "[ovl-probe] buffer guest fuera de RAM\n");
        return false;
    }
    rt.memory().zero(kStage, kStageSize);
    if (auto *dst = rt.memory().raw_pointer(kStage, bytes))
        std::memcpy(dst, raw.data(), bytes);

    // 0x08879D74 indexa la tabla de 38 pares en 0x08A07DFC; el par[1] es el
    // indice en la tabla de descriptores de 16 B en 0x08A07DF8, cuyo campo 0
    // es la base de la ventana de carga.
    const std::uint32_t count = rt.memory().load32(0x08A07E00u);
    const std::uint32_t pares = rt.memory().load32(0x08A07DFCu);
    const std::uint32_t tabla16 = rt.memory().load32(0x08A07DF8u);
    int indice = -1;
    int indice16 = -1;
    std::uint32_t span = 0;
    if (count != 0u && pares != 0u && tabla16 != 0u) {
        for (std::uint32_t i = 0; i < count; ++i) {
            const std::uint32_t idx16 = rt.memory().load32(pares + i * 8u + 4u);
            const std::uint32_t desc = tabla16 + idx16 * 16u;
            if (rt.memory().load32(desc) == info.load) {
                indice = static_cast<int>(i);
                indice16 = static_cast<int>(idx16);
                span = rt.memory().load32(desc + 4u);
                break;
            }
        }
    }
    if (indice < 0) {
        std::fprintf(stderr,
                     "[ovl-probe] el gestor no tiene ventana para %s "
                     "(pares=%u count=%u tabla16=0x%08X)\n",
                     nombre.c_str(), pares, count, tabla16);
        for (std::uint32_t i = 0; pares != 0u && i < count && i < 20u; ++i) {
            const std::uint32_t idx16 = rt.memory().load32(pares + i * 8u + 4u);
            const std::uint32_t desc = tabla16 + idx16 * 16u;
            std::fprintf(stderr, "[ovl-probe]  par[%u] idx16=%u base=0x%08X size=0x%X\n",
                         i, idx16, rt.memory().load32(desc),
                         rt.memory().load32(desc + 4u));
        }
        return false;
    }
    if (span > kStageSize) {
        std::fprintf(stderr,
                     "[ovl-probe] %s copia 0x%X B y el buffer de prueba es 0x%X\n",
                     nombre.c_str(), span, kStageSize);
        return false;
    }

    // Marcas para saber que region limpia la bss: si el texto va en load, la
    // bss empieza en load+text+data+0x40; si la cabecera va en load, en
    // load+0x80+text+data.
    const std::uint32_t bss_texto = info.load + info.text + info.data + 0x40u;
    const std::uint32_t bss_cabecera = info.load + 0x80u + info.text + info.data;
    for (std::uint32_t addr : {bss_texto, bss_cabecera}) {
        if (auto *p = rt.memory().raw_pointer(addr, 32u)) std::memset(p, 0xAA, 32u);
    }

    const std::uint32_t desc_addr =
        tabla16 + static_cast<std::uint32_t>(indice16) * 16u;
    const std::uint32_t desc8 = rt.memory().load32(desc_addr + 8u);
    const std::uint8_t desc12 = rt.memory().load8(desc_addr + 12u);
    const auto *staged = rt.memory().raw_pointer(kStage, 16u);
    std::fprintf(stderr,
                 "[ovl-probe] antes idx=%d stage=0x%08X desc8=0x%08X state=%u "
                 "stage[0..4]=%02X %02X %02X %02X\n",
                 indice, kStage, desc8, desc12, staged ? staged[0] : 0,
                 staged ? staged[1] : 0, staged ? staged[2] : 0,
                 staged ? staged[3] : 0);

    AllegrexContext c{};
    c.pc = 0x08879D74u;
    c.gpr[28] = gp;
    c.gpr[29] = 0x09E80000u;
    c.gpr[4] = static_cast<std::uint32_t>(indice);
    c.gpr[5] = kStage;
    c.gpr[31] = 0xDEADBEE0u;
    rt.memory().store32(c.gpr[29], 0xDEADBEE0u);
    // invoke_isolated_aot no continua las llamadas encadenadas que salen por
    // el despacho exterior (memcpy en 0x0897964C); se usa el bucle completo y
    // se restaura el contexto del hilo que estaba ejecutando.
    AllegrexContext saved_cpu = rt.context();
    const bool saved_stopped = rt.stopped();
    const std::string saved_reason = rt.stop_reason();
    AllegrexContext after{};
    std::string after_reason;
    bool ejecutado = false;
    try {
        rt.context() = c;
        rt.run(0x08879D74u, 500000u);
        after = rt.context();
        after_reason = rt.stop_reason();
        ejecutado = after.pc == 0xDEADBEE0u || after.gpr[2] != 0u;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "[ovl-probe] excepcion en el loader guest: %s\n", e.what());
    }
    rt.context() = saved_cpu;
    rt.stop("ovl-loader-probe");
    c = after;
    std::fprintf(stderr, "[ovl-probe] run loader: pc=0x%08X v0=0x%08X parada='%s' "
                 "(antes stopped=%d '%s')\n",
                 after.pc, after.gpr[2], after_reason.c_str(),
                 saved_stopped ? 1 : 0, saved_reason.c_str());

    const auto *load = rt.memory().raw_pointer(info.load, 0x100u);
    const bool cabecera_en_load =
        load != nullptr && std::memcmp(load, "MWo3", 4) == 0;
    const auto *en_load80 = rt.memory().raw_pointer(info.load + 0x80u, 32u);
    const bool texto_en_load =
        load != nullptr && std::memcmp(load, raw.data() + 0x80u, 32u) == 0;
    const bool texto_en_load80 =
        en_load80 != nullptr && std::memcmp(en_load80, raw.data() + 0x80u, 32u) == 0;
    auto cero = [&rt](std::uint32_t addr) {
        const auto *p = rt.memory().raw_pointer(addr, 4u);
        return p != nullptr && p[0] == 0u && p[1] == 0u && p[2] == 0u && p[3] == 0u;
    };
    const std::uint32_t desc0 = rt.memory().load32(desc_addr);
    std::fprintf(stderr,
                 "[ovl-probe] %s idx=%d idx16=%d load=0x%08X desc0=0x%08X "
                 "span=0x%X ejecutado=%d v0=0x%08X pc=0x%08X state=%u\n",
                 info.nombre.c_str(), indice, indice16, info.load, desc0, span,
                 ejecutado ? 1 : 0, c.gpr[2], c.pc,
                 rt.memory().load8(desc_addr + 12u));
    std::fprintf(stderr,
                 "[ovl-probe] cabecera_en_load=%d texto_en_load=%d "
                 "texto_en_load+0x80=%d bss_texto(0x%08X)cero=%d "
                 "bss_cabecera(0x%08X)cero=%d\n",
                 cabecera_en_load ? 1 : 0, texto_en_load ? 1 : 0,
                 texto_en_load80 ? 1 : 0, bss_texto, cero(bss_texto) ? 1 : 0,
                 bss_cabecera, cero(bss_cabecera) ? 1 : 0);
    std::fprintf(stderr, "[ovl-probe] primeros bytes en load:");
    for (std::uint32_t i = 0; i < 16u && load != nullptr; ++i)
        std::fprintf(stderr, " %02X", load[i]);
    std::fprintf(stderr, "\n");
    return ejecutado && (texto_en_load || texto_en_load80 || cabecera_en_load);
}

void pes6_thread_ended(std::uint32_t uid) { thread_finish(uid); }
bool pes6_thread_deleted(std::uint32_t uid) { return g_deleted_threads.count(uid) != 0; }

std::uint32_t pes6_thread_prio(std::uint32_t uid) {
    const auto it = g_thread_priority.find(uid);
    return it == g_thread_priority.end() ? 0x7FFFFFFFu : it->second;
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
    g_last_args_len = slot.arglen;
    std::memcpy(g_last_args, slot.args, kArgMax);
    g_last_pila = slot.pila;
    std::memcpy(g_last_nombre, slot.nombre, sizeof g_last_nombre);
    return true;
}

// Mira el siguiente hilo pendiente sin sacarlo de la cola: permite comprobar
// que hay pila antes de arrancarlo (si no, se perderia el hilo).
bool pes6_pending_thread_pila(std::uint32_t *pila, const char **nombre) {
    if (g_pending_head == g_pending_tail) return false;
    const PendingThread &slot = g_pending[g_pending_head % kPendingMax];
    if (pila != nullptr) *pila = slot.pila;
    if (nombre != nullptr) *nombre = slot.nombre;
    return true;
}

// Datos de pila del ultimo hilo extraido con pes6_take_pending_thread.
void pes6_last_thread_pila(std::uint32_t *pila, const char **nombre) {
    if (pila != nullptr) *pila = g_last_pila;
    if (nombre != nullptr) *nombre = g_last_nombre;
}

// Bytes de argumento del ultimo hilo extraido con pes6_take_pending_thread.
const std::uint8_t *pes6_last_thread_args(std::uint32_t *len) {
    *len = g_last_args_len;
    return g_last_args;
}

// Reloj unico del host: lo usan tanto el HLE como el scheduler (antes cada uno
// tenia su t0 y los vencimientos se comparaban con escalas distintas).
std::uint64_t pes6_now_us() { return now_us(); }

// Con todos los hilos bloqueados: ejecuta alarmas vencidas. Devuelve true si
// hay alarmas pendientes (aunque aun no venzan); next_due recibe el primer
// vencimiento.
std::uint64_t pes6_vblank_next_us();
void pes6_vblank_tick(Runtime &rt);
bool pes6_alarms_idle(Runtime &rt, std::uint64_t *next_due) {
    wake_threads_being_waited();
    pes6_vblank_tick(rt);
    if (const std::uint64_t vb = pes6_vblank_next_us(); vb != 0u) {
        // El vblank asincrono mantiene vivo al scheduler aunque todo duerma.
        if (g_alarms.empty()) { *next_due = vb; return true; }
    }
    if (g_alarms.empty()) {
        if (g_thread_end_waiters.empty() || g_espera_desde == 0u) return false;
        *next_due = g_espera_desde + 4000000u;  // vence el respaldo
        return true;
    }
    AllegrexContext c{};
    c.gpr[29] = 0x09F00000u;
    fire_alarms(rt, c);
    std::uint64_t d = UINT64_MAX;
    for (const auto &[uid, a] : g_alarms) d = std::min(d, a.due);
    if (!g_thread_end_waiters.empty() && g_espera_desde != 0u)
        d = std::min(d, g_espera_desde + 4000000u);
    *next_due = d;
    return !g_alarms.empty();
}
std::uint64_t pes6_time_scale() { return time_scale(); }

// sceCtrlReadBufferPositive bloquea hasta la siguiente muestra del mando, que
// se genera una vez por vblank (PPSSPP/hardware). La primera lectura de cada
// hilo en un vblank vuelve ya; una segunda lectura en el mismo vblank duerme al
// hilo hasta el siguiente borde. El bucle del reproductor de video de
// `user_main` (ReadBuffer -> PowerTick -> ReferEventFlagStatus -> WaitEventFlag
// ya cumplido -> CheckCallback) no tiene otra espera: sin esto giraba 5 M de
// llamadas por segundo y los hilos psmf (prio 61-64) no corrian, asi que el
// video salia a 1-2 FPS con el guard de anti-inanicion como unico respiro.
void pes6_ctrl_wait_sample(Runtime &rt) {
    static std::map<std::int32_t, std::uint64_t> ultima;  // hilo -> vblank leido
    const std::int32_t uid = runtime_thread_uid();
    const std::uint64_t now = now_us();
    const std::uint64_t v = vblank_actual(now);
    auto it = ultima.find(uid);
    if (it != ultima.end() && it->second == v) {
        g_block = {true, true, 0u, siguiente_vblank(), static_cast<std::uint32_t>(uid)};
        rt.request_yield();
        it->second = v + 1u;  // al despertar ya estara en el vblank siguiente
        return;
    }
    ultima[uid] = v;
}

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
    // Modos de sceKernelWaitEventFlag, como en la PSP (pspthreadman.h y
    // PPSSPP): WAITAND=0x00, WAITOR=0x01, WAITCLEARALL=0x10, WAITCLEAR=0x20.
    // Antes se tomaba 0x20 como OR y 0x40 como "limpiar": con 0x20 (limpiar)
    // el flag nunca se limpiaba, la espera del juego (bit 2, modo 0x20) volvia
    // siempre al instante y `user_main` giraba sin bloquear en el bucle del
    // video, dejando sin turno a los hilos `psmf`.
    return (wait & 0x01u) != 0u ? (value & bits) != 0u : (value & bits) == bits;
}

// Limpieza al cumplirse la espera: WAITCLEARALL borra todo el flag y WAITCLEAR
// solo los bits esperados.
void event_clear(std::uint32_t &value, std::uint32_t bits, std::uint32_t wait) {
    if ((wait & 0x10u) != 0u) value = 0u;
    else if ((wait & 0x20u) != 0u) value &= ~bits;
}

// Diagnostico acotado de eventos (los psmf usan 437/438/441): primeras 300
// operaciones, sin variable de entorno para que salga tambien en el APK.
bool evento_log_activo() {
    static unsigned n = 0;
    return n++ < 300u;
}

// Igual para semaforos: primeras 400 operaciones (handshake de los psmf).
bool sema_log_activo() {
    static unsigned n = 0;
    return n++ < 400u;
}

void install_thread_extras(Runtime &rt) {
    const auto wake_events = [](EventFlagState &flag) {
        for (auto it = flag.waiters.begin(); it != flag.waiters.end();) {
            if (event_matches(flag.bits, it->bits, it->wait)) {
                event_clear(flag.bits, it->bits, it->wait);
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
        flag.name = safe_name(rt, c.gpr[4]);
        g_events[uid] = std::move(flag);
        std::fprintf(stderr, "[evt] create uid=%u '%s' attr=%X bits=%X\n",
                     uid, flag.name.c_str(), c.gpr[5], c.gpr[6]);
        c.gpr[2] = uid;
    });
    rt.register_hle("ThreadManForUser", 0x1FB15A32u, [wake_events](Runtime &, AllegrexContext &c) {
        auto it = g_events.find(c.gpr[4]);
        if (std::getenv("PES6_EVT_LOG") || evento_log_activo()) {
            std::fprintf(stderr, "[evt] set uid=%u bits=%X %s hilo=%d\n", c.gpr[4],
                         c.gpr[5], it != g_events.end() ? "ok" : "NO EXISTE",
                         runtime_thread_uid());
        }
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
        const bool listo = event_matches(flag.bits, bits, wait);
        if (std::getenv("PES6_EVT_LOG") || evento_log_activo()) {
            std::fprintf(stderr, "[evt] wait uid=%u bits=%X modo=%X hilo=%d listo=%d\n",
                         c.gpr[4], bits, wait, runtime_thread_uid(), int(listo));
        }
        if (listo) {
            if (c.gpr[7]) rt.memory().store32(c.gpr[7], flag.bits);
            event_clear(flag.bits, bits, wait);
            c.gpr[2] = 0u;
            return;
        }
        const std::uint32_t timeout_ptr = c.gpr[8];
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

    // sceKernelWaitThreadEnd(+CB): bloquea hasta que el hilo termina.
    for (std::uint32_t nid : {0x278C0DF5u, 0x840E8133u}) {
        rt.register_hle("ThreadManForUser", nid, [](Runtime &rt, AllegrexContext &c) {
            const std::uint32_t uid = c.gpr[4];
            if (g_thread_started.count(uid) == 0u || g_thread_done.count(uid) != 0u) {
                c.gpr[2] = 0u;  // dormido, terminado o desconocido: estado de salida 0
                return;
            }
            const std::uint32_t timeout_ptr = c.gpr[5];
            if (timeout_ptr != 0u && rt.memory().load32(timeout_ptr) == 0u) {
                c.gpr[2] = 0x8002012Eu;  // timeout 0 y el hilo sigue vivo
                return;
            }
            std::fprintf(stderr, "[hle] WaitThreadEnd hilo=%d espera uid=%u (ra=0x%08X)\n",
                         runtime_thread_uid(), uid, c.gpr[31]);
            g_thread_end_waiters[uid].push_back(
                static_cast<std::uint32_t>(runtime_thread_uid()));
            g_block = {true, false, 0u, 0u,
                       static_cast<std::uint32_t>(runtime_thread_uid())};
            rt.request_yield();
            c.gpr[2] = 0u;
        });
    }

    // Callbacks y alarmas: se aceptan y se registran; CheckCallback los ejecuta.
    rt.register_hle("ThreadManForUser", 0xE81CAF8Fu, [](Runtime &rt, AllegrexContext &c) {
        const std::uint32_t uid = g_next_callback++;
        g_callbacks[uid] = {c.gpr[5], c.gpr[6], {}};
        std::fprintf(stderr, "[hle] callback '%s' uid=%u\n",
                     safe_name(rt, c.gpr[4]).c_str(), uid);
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
        g_alarms[uid] = {c.gpr[5], c.gpr[6], c.gpr[4], now_us() + c.gpr[4]};
        std::fprintf(stderr, "[alarm] set uid=%u handler=0x%08X delay=%u\n", uid, c.gpr[5], c.gpr[4]);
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
        thread_finish(static_cast<std::uint32_t>(runtime_thread_uid()));
        c.pc = 0u;
        c.gpr[2] = 0u;
    });
    for (std::uint32_t nid : {0x9FA03CD3u, 0x383F7BCCu}) {
        rt.register_hle("ThreadManForUser", nid, [](Runtime &, AllegrexContext &c) {
            g_threads.erase(c.gpr[4]);
            g_thread_priority.erase(c.gpr[4]);
            g_deleted_threads.insert(c.gpr[4]);
            thread_finish(c.gpr[4]);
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
            addr = c.gpr[8];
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
        const std::string nombre = safe_name(rt, c.gpr[5]);
        pes6_ram_heap(uid, nombre.c_str(), type, addr, size);
        std::fprintf(stderr, "[hle] alloc type=%u %u B -> 0x%08X (uid %u '%s')\n",
                     type, size, addr, uid, nombre.c_str());
        ret0(c, uid);
    });
    rt.register_hle("SysMemUserForUser", 0x9D9A5BA1u, [](Runtime &, AllegrexContext &c) {
        const auto it = g_blocks.find(c.gpr[4]);
        ret0(c, it == g_blocks.end() ? 0u : it->second);
    });
    rt.register_hle("SysMemUserForUser", 0xB6D61D02u, [](Runtime &, AllegrexContext &c) {
        pes6_ram_heap_libre(c.gpr[4]);
        ret0(c);
    });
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
        // Copia de fotograma de video (destino en los framebuffers del guest).
        // El juego solo la hace cuando el video y el audio van sincronizados:
        // si no aparece, el video se queda en negro aunque haya sonido.
        if (dst >= 0x04000000u && dst < 0x04200000u && len >= 0x40000u) {
            static unsigned n = 0;
            if (n < 3u || n % 300u == 0u)
                std::fprintf(stderr,
                             "[video] DmacMemcpy #%u dst=0x%08X src=0x%08X len=0x%X t=%llums\n",
                             n, dst, src, len,
                             static_cast<unsigned long long>(pes6_now_us() / 1000u));
            ++n;
        }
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
        // Arg de sceKernelCreateThread: a0=nombre, a1=entry, a2=prioridad,
        // a3=tamano de pila. El orden del scheduler usa la prioridad real
        // (menor = antes), como en la PSP: At3 (0x10) corre primero en slices
        // cortos y termina pronto, en vez de morir de hambre ~10 s con el
        // orden por tamano de pila. PES6_THREAD_ORDER=pila restaura el modo
        // anterior (bring-up a -O0).
        g_threads[uid] = {c.gpr[5], c.gpr[6], name, c.gpr[7]};
        static const bool por_pila = [] {
            const char *e = std::getenv("PES6_THREAD_ORDER");
            return e && std::string(e) == "pila";
        }();
        g_thread_priority[uid] = por_pila ? c.gpr[7] : c.gpr[6];
        std::fprintf(stderr,
                     "[hle] create thread '%s' uid=%u entry=0x%08X prio=%u pila=%u\n",
                     name, uid, c.gpr[5], c.gpr[6], c.gpr[7]);
        ret0(c, uid);
    });
    rt.register_hle("ThreadManForUser", 0xF475845Du, [](Runtime &rt, AllegrexContext &c) {
        const std::uint32_t uid = c.gpr[4];
        const auto it = g_threads.find(uid);
        if (it != g_threads.end()) {
            g_thread_done.erase(uid);
            g_thread_started.insert(uid);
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
                PendingThread &slot = g_pending[g_pending_tail % kPendingMax];
                slot.uid = uid;
                slot.entry = it->second.entry;
                slot.pila = it->second.pila;
                std::snprintf(slot.nombre, sizeof slot.nombre, "%s",
                              it->second.name.c_str());
                slot.arglen = c.gpr[5];
                slot.argp = c.gpr[6];
                if (slot.argp != 0u && slot.arglen != 0u) {
                    const std::uint32_t n = std::min(slot.arglen, kArgMax);
                    for (std::uint32_t i = 0; i < n; ++i)
                        slot.args[i] = rt.memory().load8(slot.argp + i);
                    slot.arglen = n;
                } else {
                    slot.arglen = 0;
                }
                ++g_pending_tail;
            }
            std::fprintf(stderr, "[hle] start thread uid=%u entry=0x%08X\n", uid, it->second.entry);
        }
        ret0(c);
    });
    for (std::uint32_t nid : {0xCEADEB47u, 0x68DA9E36u}) {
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
        if (std::getenv("PES6_SYNC_LOG") || sema_log_activo()) {
            std::fprintf(stderr, "[sema] wait id=%u count=%u need=%u hilo=%d\n", id,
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
    rt.register_hle("ThreadManForUser", 0x3F53E640u, [](Runtime &rt, AllegrexContext &c) {
        const std::uint32_t id = c.gpr[4];
        // Semaforo inexistente: devolver error en vez de bloquear para siempre.
        if (g_semas.find(id) == g_semas.end()) {
            ret0(c, 0x800201A8u);  // SCE_KERNEL_ERROR_UNKNOWN_SEMID
            return;
        }
        auto &sema = g_semas[id];
        if (std::getenv("PES6_SYNC_LOG") || sema_log_activo()) {
            std::fprintf(stderr, "[sema] signal id=%u waiters=%zu hilo=%d\n", id,
                         sema.waiters.size(), runtime_thread_uid());
        }
        if (!sema.waiters.empty()) {
            const std::uint32_t despierta = sema.waiters.front();
            g_woken.push_back(despierta);
            sema.waiters.pop_front();
            // Expulsion como en PSP: un hilo de mayor prioridad (valor menor)
            // despertado por la senal toma la CPU de inmediato.
            if (pes6_thread_prio(despierta) <
                pes6_thread_prio(static_cast<std::uint32_t>(runtime_thread_uid())))
                rt.request_yield();
        } else {
            ++sema.count;
        }
        ret0(c);
    });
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
        std::uint32_t botones = g_buttons;
        {
            // Entrada guionizada para pruebas nativas (sin pantalla tactil):
            // PES6_PAD_MASK=hex, PES6_PAD_START_MS, PES6_PAD_PERIOD_MS, PES6_PAD_HOLD_MS.
            static const std::uint32_t mask = [] {
                const char *e = std::getenv("PES6_PAD_MASK");
                return e ? static_cast<std::uint32_t>(std::strtoul(e, nullptr, 16)) : 0u;
            }();
            if (mask != 0u) {
                auto envu = [](const char *k, std::uint64_t d) {
                    const char *e = std::getenv(k);
                    return e ? std::strtoull(e, nullptr, 0) : d;
                };
                static const std::uint64_t ini = envu("PES6_PAD_START_MS", 14000);
                static const std::uint64_t per = envu("PES6_PAD_PERIOD_MS", 800);
                static const std::uint64_t hold = envu("PES6_PAD_HOLD_MS", 200);
                const std::uint64_t t = now_us() / 1000u;
                if (t >= ini && (t - ini) % per < hold) botones |= mask;
            }
        }
        rt.memory().store32(dst + 4, botones);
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
        pes6_ram_framebuffer(c.gpr[4], c.gpr[5], c.gpr[6]);
#ifdef PES6_HAVE_VULKAN
        pes6::ge::pes6_ge_set_framebuffer(c.gpr[4], c.gpr[5], c.gpr[6]);
#endif
        ret0(c);
    });  // SetFrameBuf
    rt.register_hle("sceDisplay", 0x0E20F177u, [](Runtime &, AllegrexContext &c) {
        g_display_mode = c.gpr[4];
        ret0(c);
    });  // SetMode
    // 0x984C27E7 WaitVblankStart, 0x46F186C3 WaitVblankStartCB, 0x36CDFADE
    // WaitVblank, 0x8EB9EC49 WaitVblankCB: duermen hasta el siguiente borde.
    for (std::uint32_t nid : {0x984C27E7u, 0x46F186C3u, 0x36CDFADEu, 0x8EB9EC49u}) {
        rt.register_hle("sceDisplay", nid, [nid](Runtime &rt, AllegrexContext &c) {
            if (std::getenv("PES6_VBLANK_LOG")) {
                std::fprintf(stderr, "[vblank] nid=0x%08X ra=0x%08X sp=0x%08X hilo=%d\n", nid,
                             c.gpr[31], c.gpr[29], runtime_thread_uid());
            }
            pes6_fire_vblank_handler(rt, c);
            fire_alarms(rt, c);
            g_block = {true, true, 0u, siguiente_vblank(),
                       static_cast<std::uint32_t>(runtime_thread_uid())};
            rt.request_yield();
            ret0(c);
        });
    }
    // 0x9C6EAAD7 GetVcount: contador de vblank sin bloquear. El juego lo sondea
    // esperando que cambie; devolver 0 fijo (y dormir) lo dejaba en bucle.
    rt.register_hle("sceDisplay", 0x9C6EAAD7u, [](Runtime &, AllegrexContext &c) {
        ret0(c, static_cast<std::uint32_t>(vblank_actual(now_us())));
    });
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
    // La PSP devuelve un float en $f0 (59.94); el juego calcula con el su
    // temporizacion de video (90000 / fps), asi que v0 solo no basta.
    rt.register_hle("sceDisplay", 0xDBA6C4C4u, [](Runtime &, AllegrexContext &c) {
        c.fpr[0] = 59.94005994f;
        ret0(c, 60u);
    });  // GetFramePerSec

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
        if (g_vfs.count(static_cast<int>(c.gpr[4])) != 0) {
            ret0(c, static_cast<std::uint32_t>(-1));  // VFS de solo lectura
            return;
        }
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
            // PollAsync devuelve 0 si ya termino (1 = en curso); WaitAsync devuelve 0.
            ret0(c, 0u);
        });
    }
    rt.register_hle("IoFileMgrForUser", 0xACE946E8u, [](Runtime &rt, AllegrexContext &c) {
        // sceIoGetstat(path, SceIoStat*): 88 bytes. Para los ficheros de la UMD
        // st_private[0] (+0x40) es el sector inicial, que el juego usa para abrir
        // por "sce_lbn0x..." (PPSSPP lo rellena igual).
        const std::string path = rt.memory().read_c_string(c.gpr[4], 512);
        rt.memory().zero(c.gpr[5], 88);
        const std::string host = translate(path);
        const auto barra = host.rfind('/');
        const std::string nombre = barra == std::string::npos ? host : host.substr(barra + 1);
        for (const auto &a : kLbnArchivos) {
            if (nombre != a.nombre) continue;
            std::uint64_t tam = a.tam;
            if (FILE *f = std::fopen(host.c_str(), "rb")) {
                std::fseek(f, 0, SEEK_END);
                tam = static_cast<std::uint64_t>(std::ftell(f));
                std::fclose(f);
            }
            rt.memory().store32(c.gpr[5], 0x2124u);  // archivo, lectura
            rt.memory().store32(c.gpr[5] + 4u, 1u);
            rt.memory().store32(c.gpr[5] + 8u, static_cast<std::uint32_t>(tam));
            rt.memory().store32(c.gpr[5] + 12u, static_cast<std::uint32_t>(tam >> 32u));
            rt.memory().store32(c.gpr[5] + 0x40u, a.lba);
            break;
        }
        ret0(c);
    });
    rt.register_hle("IoFileMgrForUser", 0x54F5FB11u, [](Runtime &, AllegrexContext &c) { ret0(c); });
    // ModuleMgr, sceUtility y sceMpeg viven en hle_extra.cpp y se registran al
    // final para sustituir estos stubs heredados.
    install_thread_extras(rt);
    pes6_install_extra_hle(rt);
    // UMD: el juego espera que su callback reciba el estado del disco
    // (PRESENT|INITED|READY) para salir del bucle de arranque; el callback
    // solo se ejecuta desde sceKernelCheckCallback, como en la consola.
    rt.register_hle("sceUmdUser", 0xAEE7404Du, [](Runtime &, AllegrexContext &c) {  // RegisterUMDCallBack
        const auto it = g_callbacks.find(c.gpr[4]);
        if (it == g_callbacks.end()) { c.gpr[2] = 0x80010016u; return; }
        g_umd_callback = c.gpr[4];
        it->second.pending.push_back(kUmdReady);
        c.gpr[2] = 0u;
    });
    rt.register_hle("sceUmdUser", 0xC6183D47u, [](Runtime &, AllegrexContext &c) {  // Activate
        const auto it = g_callbacks.find(g_umd_callback);
        if (it != g_callbacks.end()) it->second.pending.push_back(kUmdReady);
        c.gpr[2] = 0u;
    });
    rt.register_hle("ThreadManForUser", 0x349D6D6Cu, [](Runtime &rt, AllegrexContext &c) {  // CheckCallback
        std::uint32_t ran = 0u;
        for (auto &[uid, cb] : g_callbacks) {
            if (cb.pending.empty()) continue;
            const std::vector<std::uint32_t> queue = std::move(cb.pending);
            cb.pending.clear();
            if (!cb.function || !rt.has_function(cb.function)) continue;
            for (const std::uint32_t notify : queue) {
                AllegrexContext ctx{};
                ctx.pc = cb.function;
                ctx.gpr[4] = 1u;
                ctx.gpr[5] = notify;
                ctx.gpr[6] = cb.arg;
                ctx.gpr[29] = 0x09F00000u;
                (void)rt.invoke_isolated_aot(cb.function, ctx);
                ++ran;
            }
            (void)uid;
        }
        c.gpr[2] = ran;
    });
    rt.register_hle("LoadExecForUser", 0x4AC57943u, [](Runtime &, AllegrexContext &c) { ret0(c); });
}

// ---- API del mapa de RAM en vivo (hle_ram.hpp) --------------------------
void pes6_ram_heap(std::uint32_t uid, const char *nombre, std::uint32_t tipo,
                   std::uint32_t addr, std::uint32_t tam) {
    g_ram_bloques[uid] = {nombre != nullptr ? nombre : "?", tipo, addr, tam};
}

void pes6_ram_heap_libre(std::uint32_t uid) { g_ram_bloques.erase(uid); }

void pes6_ram_overlay(int id, const char *nombre, std::uint32_t load,
                      std::uint32_t text, std::uint32_t data, std::uint32_t bss,
                      Runtime &rt) {
    (void)rt;
    OverlayRam &o = g_ram_overlays[id];
    o.nombre = nombre != nullptr ? nombre : "?";
    o.load = load;
    o.text = text;
    o.data = data;
    o.bss = bss;
    o.montado = true;
    // La copia del guest puede no estar hecha al montar: la linea base del
    // hash se toma en el primer volcado.
    o.hash = 0u;
    o.con_base = false;
    for (auto &kv : g_ram_overlays) {
        if (kv.first != id && kv.second.load == load) kv.second.montado = false;
    }
}

void pes6_ram_framebuffer(std::uint32_t addr, std::uint32_t stride,
                          std::uint32_t fmt) {
    FbRam &f = g_ram_fbs[addr];
    f.stride = stride;
    f.fmt = fmt;
    ++f.veces;
}

std::uint32_t pes6_ram_pila_asignar(std::uint32_t uid, const char *nombre,
                                    std::uint32_t pedido, std::uint32_t *base,
                                    std::uint32_t *tam) {
    return ram_pila_asignar_impl(uid, nombre, pedido, base, tam) ? 1u : 0u;
}

void pes6_ram_pila_liberar(std::uint32_t uid) { ram_pila_liberar_impl(uid); }

std::uint32_t pes6_ram_pila_cabe(std::uint32_t pedido) {
    return ram_pila_cabe_impl(pedido) ? 1u : 0u;
}

void pes6_ram_volcar(Runtime &rt, const char *motivo) {
    const unsigned long long t_ms =
        static_cast<unsigned long long>(now_us() / 1000u);
    std::fprintf(stderr, "[ram] ---- %s t=%llums ----\n",
                 motivo != nullptr ? motivo : "?", t_ms);

    std::uint64_t usado = 0;
    for (const auto &kv : g_ram_bloques) usado += kv.second.tam;
    const std::uint64_t capacidad = kHeapEnd - kHeapStart;
    std::fprintf(stderr,
                 "[ram] heap 0x%08X-0x%08X usado=%llu libre=%llu bloques=%zu\n",
                 kHeapStart, kHeapEnd, static_cast<unsigned long long>(usado),
                 static_cast<unsigned long long>(capacidad - std::min(usado, capacidad)),
                 g_ram_bloques.size());
    for (const auto &kv : g_ram_bloques) {
        std::fprintf(stderr,
                     "[ram]   heap uid=%u '%s' tipo=%u base=0x%08X tam=0x%X fin=0x%08X\n",
                     kv.first, kv.second.nombre.c_str(), kv.second.tipo,
                     kv.second.addr, kv.second.tam, kv.second.addr + kv.second.tam);
    }

    ram_pilas_iniciar();
    std::uint64_t pilas_usadas = 0;
    for (const auto &kv : g_ram_pilas) pilas_usadas += kv.second.tam;
    std::uint64_t hueco_max = 0;
    for (const auto &kv : g_ram_huecos) {
        hueco_max = std::max<std::uint64_t>(hueco_max, kv.second);
    }
    std::fprintf(stderr,
                 "[ram] pilas 0x%08X-0x%08X usadas=%llu hueco_max=%llu hilos=%zu "
                 "fallos=%llu\n",
                 kPilasBase, kPilasFin,
                 static_cast<unsigned long long>(pilas_usadas),
                 static_cast<unsigned long long>(hueco_max), g_ram_pilas.size(),
                 static_cast<unsigned long long>(g_ram_pila_fallos));
    for (const auto &kv : g_ram_pilas) {
        std::fprintf(stderr,
                     "[ram]   pila uid=%u '%s' base=0x%08X tam=0x%X sp=0x%08X\n",
                     kv.second.uid, kv.second.nombre.c_str(), kv.second.base,
                     kv.second.tam, kv.second.base + kv.second.tam - 16u);
    }

    int montados = 0;
    for (const auto &kv : g_ram_overlays) {
        if (kv.second.montado) ++montados;
    }
    std::fprintf(stderr, "[ram] overlays montados=%d conocidos=%zu\n", montados,
                 g_ram_overlays.size());
    for (auto &kv : g_ram_overlays) {
        OverlayRam &o = kv.second;
        if (!o.montado) continue;
        const char *estado = "SIN_TEXTO";
        const auto *p = rt.memory().raw_pointer(o.load, o.text);
        if (p != nullptr && o.text != 0u) {
            const std::uint64_t h = ram_hash(p, o.text);
            if (!o.con_base) {
                o.hash = h;
                o.con_base = true;
                estado = "BASE";
            } else {
                estado = h == o.hash ? "INTACTO" : "CAMBIADO";
            }
        }
        std::fprintf(stderr,
                     "[ram]   overlay id=%d %s load=0x%08X text=0x%X bss=0x%X "
                     "fin=0x%08X %s\n",
                     kv.first, o.nombre.c_str(), o.load, o.text, o.bss,
                     o.load + 0x40u + o.text + o.data + o.bss, estado);
    }

    for (const auto &kv : g_ram_fbs) {
        const std::uint32_t bpp = kv.second.fmt == 3u ? 4u : 2u;
        std::fprintf(stderr,
                     "[ram]   fb 0x%08X stride=%u fmt=%u tam=%u veces=%llu\n",
                     kv.first, kv.second.stride, kv.second.fmt,
                     kv.second.stride * 272u * bpp,
                     static_cast<unsigned long long>(kv.second.veces));
    }

    // Estado del reproductor PMF que consulta el hilo psmf display antes de
    // llamar a sceDisplaySetFrameBuf (bucle 0x08821450-0x088215D0).
    {
        std::uint32_t g38 = 0u, g3c = 0u, g40 = 0u;
        const auto &mem = rt.memory();
        if (mem.contains(0x089B0138u, 12u)) {
            g38 = mem.load32(0x089B0138u);
            g3c = mem.load32(0x089B013Cu);
            g40 = mem.load32(0x089B0140u);
        }
        std::fprintf(stderr, "[ram] pmf 089B0138=%08X 089B013C=%08X 089B0140=%08X\n",
                     g38, g3c, g40);
    }
    std::fprintf(stderr, "[ram] host rss=%lluKB\n",
                 static_cast<unsigned long long>(ram_rss_kb()));
}

}  // namespace psprecomp

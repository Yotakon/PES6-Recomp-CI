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
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <string>

#include "ge/ge_list.hpp"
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

void capture_list(Runtime &rt, std::uint32_t list, std::uint32_t stall,
                  const char *tag, std::uint32_t id) {
    init_config();
    std::size_t wanted = pes6::ge::guess_length(list, stall, kMaxListBytes);
    if (wanted <= 4u) wanted = kDefaultListBytes;
    std::size_t got = 0;
    const std::uint8_t *data = read_guest(rt, list, wanted, got);
    if (data == nullptr) {
        std::fprintf(stderr, "[ge] %s id=%u lista 0x%08X no legible\n", tag, id,
                     list);
        return;
    }
    const auto stats = pes6::ge::scan(data, got);
    if (g_dump_enabled) {
        std::string path;
        const auto words = pes6::ge::dump_to_file(data, got, g_dump_dir, g_list_index,
                                            &path);
        std::fprintf(stderr, "[ge] volcada %s (%zu palabras)\n", path.c_str(),
                     words);
    }
    std::fprintf(stderr, "[ge] %s id=%u list=0x%08X stall=0x%08X %s\n", tag, id,
                 list, stall, stats.json(static_cast<std::uint32_t>(got)).c_str());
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

}  // namespace

void pes6_install_ge(Runtime &rt) {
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
            const std::uint32_t id = g_next_list_id++;
            g_list_stall[id] = stall;
            capture_list(rt_, list, stall,
                         nid == 0xAB49E76Au ? "enqueue" : "enqueue-head", id);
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

    // Sync/draw-sync: las listas ya se han procesado de forma sincrona.
    for (std::uint32_t nid : {0x03444EB4u, 0xB287BD61u}) {
        rt.register_hle("sceGe_user", nid, [](Runtime &, AllegrexContext &c) {
            if (log_event()) {
                std::fprintf(stderr, "[ge] sync id=%u mode=%u\n", c.gpr[4], c.gpr[5]);
            }
            c.gpr[2] = 0u;
        });
    }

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

    rt.register_hle("sceGe_user", 0xA4FC06A4u, [](Runtime &, AllegrexContext &c) {
        const std::uint32_t id = g_next_callback_id++;
        if (log_event()) {
            std::fprintf(stderr, "[ge] set-callback id=%u data=0x%08X\n", id, c.gpr[5]);
        }
        c.gpr[2] = id;
    });
    rt.register_hle("sceGe_user", 0x05DB22CEu, [](Runtime &, AllegrexContext &c) {
        if (log_event()) std::fprintf(stderr, "[ge] unset-callback id=%u\n", c.gpr[4]);
        c.gpr[2] = 0u;
    });
}

}  // namespace psprecomp

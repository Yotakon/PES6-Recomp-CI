// HLE real del arranque de PES 6: memoria, tiempo, ctrl, display, io y
// primitivas de hilos. Sustituye los stubs generados para estos NID.
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "psprecomp/runtime.hpp"

namespace psprecomp {
namespace {

std::uint32_t g_heap_next = 0x09C00000u;          // crece hacia arriba
std::map<std::uint32_t, std::uint32_t> g_blocks;  // uid -> direccion
std::uint32_t g_next_uid = 0x1000u;
std::map<int, FILE *> g_files;
int g_next_fd = 3;
std::uint32_t g_buttons = 0;
std::uint16_t g_lx = 128, g_ly = 128;

const auto g_t0 = std::chrono::steady_clock::now();

std::uint64_t now_us() {
    const auto d = std::chrono::steady_clock::now() - g_t0;
    return std::chrono::duration_cast<std::chrono::microseconds>(d).count();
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

}  // namespace

void pes6_install_core_hle(Runtime &rt) {
    auto &mem = rt.memory();

    // ---- SysMemUserForUser -------------------------------------------------
    rt.register_hle("SysMemUserForUser", 0x7591C7DBu, [](Runtime &, AllegrexContext &c) { ret0(c); });
    rt.register_hle("SysMemUserForUser", 0xF77D77CBu, [](Runtime &, AllegrexContext &c) { ret0(c); });
    rt.register_hle("SysMemUserForUser", 0x237DBD4Fu, [](Runtime &, AllegrexContext &c) {
        const std::uint32_t size = (c.gpr[5] + 63u) & ~63u;  // a1 = tamano
        const std::uint32_t addr = g_heap_next;
        g_heap_next += size;
        const std::uint32_t uid = g_next_uid++;
        g_blocks[uid] = addr;
        std::fprintf(stderr, "[hle] alloc %u B -> 0x%08X (uid %u)\n", size, addr, uid);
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
        std::fprintf(stderr, "[hle] create thread '%s' entry=0x%08X prio=%u\n", name, c.gpr[5], c.gpr[7]);
        ret0(c, g_next_uid++);
    });
    for (std::uint32_t nid : {0xF475845Du, 0x278C0DF5u, 0xCEADEB47u, 0x68DA9E36u}) {
        rt.register_hle("ThreadManForUser", nid, [](Runtime &, AllegrexContext &c) { ret0(c); });
    }
    rt.register_hle("ThreadManForUser", 0xD6DA4BA1u, [](Runtime &, AllegrexContext &c) { ret0(c, g_next_uid++); });
    rt.register_hle("ThreadManForUser", 0x55C20A00u, [](Runtime &, AllegrexContext &c) { ret0(c, g_next_uid++); });
    for (std::uint32_t nid : {0x3F53E640u, 0x4E3A1105u, 0x1FB15A32u, 0x402FCF22u}) {
        rt.register_hle("ThreadManForUser", nid, [](Runtime &, AllegrexContext &c) { ret0(c); });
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
    rt.register_hle("sceDisplay", 0x289D82FEu, [](Runtime &, AllegrexContext &c) { ret0(c); });  // SetFrameBuf
    rt.register_hle("sceDisplay", 0x0E20F177u, [](Runtime &, AllegrexContext &c) { ret0(c); });  // SetMode
    for (std::uint32_t nid : {0x984C27E7u, 0x9C6EAAD7u, 0x773DD3A3u, 0xEEDA2E54u,
                              0x46F186C3u, 0xDBA6C4C4u}) {
        rt.register_hle("sceDisplay", nid, [](Runtime &, AllegrexContext &c) { ret0(c); });
    }

    // ---- ficheros ----------------------------------------------------------
    rt.register_hle("IoFileMgrForUser", 0x109F50BCu, [](Runtime &rt, AllegrexContext &c) {
        const std::string path = rt.memory().read_c_string(c.gpr[4], 512);
        const std::string host = translate(path);
        const int flags = static_cast<int>(c.gpr[5]);
        const char *mode = (flags & 3) == 1 ? "rb" : (flags & 3) == 2 ? "wb" : "rb+";
        FILE *f = std::fopen(host.c_str(), mode);
        if (!f) {
            std::fprintf(stderr, "[hle] open FAIL '%s' -> %s (flags %d)\n", path.c_str(), host.c_str(), flags);
            ret0(c, static_cast<std::uint32_t>(-1));
            return;
        }
        const int fd = g_next_fd++;
        g_files[fd] = f;
        std::fprintf(stderr, "[hle] open '%s' fd=%d\n", path.c_str(), fd);
        ret0(c, static_cast<std::uint32_t>(fd));
    });
    rt.register_hle("IoFileMgrForUser", 0x810C4BC3u, [](Runtime &, AllegrexContext &c) {
        const auto it = g_files.find(static_cast<int>(c.gpr[4]));
        if (it != g_files.end()) { std::fclose(it->second); g_files.erase(it); }
        ret0(c);
    });
    rt.register_hle("IoFileMgrForUser", 0x6A638D83u, [](Runtime &rt, AllegrexContext &c) {
        const auto it = g_files.find(static_cast<int>(c.gpr[4]));
        if (it == g_files.end()) { ret0(c, static_cast<std::uint32_t>(-1)); return; }
        const std::uint32_t len = c.gpr[6];
        auto *dst = rt.memory().raw_pointer(c.gpr[5], len);
        const std::size_t got = dst ? std::fread(dst, 1, len, it->second) : 0;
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
        const auto it = g_files.find(static_cast<int>(c.gpr[4]));
        if (it == g_files.end()) { ret0(c, static_cast<std::uint32_t>(-1)); return; }
        const std::int32_t off = static_cast<std::int32_t>(c.gpr[5]);
        const int whence = c.gpr[6] == 0 ? SEEK_SET : c.gpr[6] == 1 ? SEEK_CUR : SEEK_END;
        std::fseek(it->second, off, whence);
        ret0(c, static_cast<std::uint32_t>(std::ftell(it->second)));
    });
    rt.register_hle("IoFileMgrForUser", 0xACE946E8u, [](Runtime &rt, AllegrexContext &c) {
        rt.memory().zero(c.gpr[5], 104);  // SceIoStat
        ret0(c);
    });
    rt.register_hle("IoFileMgrForUser", 0x54F5FB11u, [](Runtime &, AllegrexContext &c) { ret0(c); });
    rt.register_hle("LoadExecForUser", 0x4AC57943u, [](Runtime &, AllegrexContext &c) { ret0(c); });
}

}  // namespace psprecomp

// Generado por tools/hle_stubs.py. Stubs HLE provisionales de PES 6.
#include <cstdio>
#include <cstdlib>
#include <set>

#include "psprecomp/runtime.hpp"

namespace psprecomp {
namespace {
// Registra una sola vez cada stub provisional que el juego llega a llamar
// (maximo 400 lineas), para ver en el log de Android que HLE falta. Con
// PES6_HLE_LOG=N se registran ademas las N primeras llamadas repetidas.
int g_hle_log_budget = -1;
std::set<std::uint64_t> g_hle_seen;
void log_hle(const char *lib, std::uint32_t nid) {
    if (g_hle_log_budget < 0) {
        const char *env = std::getenv("PES6_HLE_LOG");
        g_hle_log_budget = env ? std::atoi(env) : 0;
    }
    const std::uint64_t key = (static_cast<std::uint64_t>(lib[3]) << 40) ^
                              (static_cast<std::uint64_t>(lib[4]) << 32) ^ nid;
    if (g_hle_seen.size() < 400 && g_hle_seen.insert(key).second) {
        std::fprintf(stderr, "[hle-stub] %s::0x%08X (primera llamada)\n", lib, nid);
    }
    if (g_hle_log_budget > 0) {
        --g_hle_log_budget;
        std::fprintf(stderr, "[hle] %s::0x%08X\n", lib, nid);
    }
}
}  // namespace

void register_pes6_hle(Runtime &rt) {
    rt.register_hle("sceCtrl", 0x1F4011E6u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceCtrl", 0x1F4011E6u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceCtrl", 0x1F803938u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceCtrl", 0x1F803938u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceCtrl", 0x6A2774F3u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceCtrl", 0x6A2774F3u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceDisplay", 0x0E20F177u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceDisplay", 0x0E20F177u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceDisplay", 0x289D82FEu, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceDisplay", 0x289D82FEu);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceDisplay", 0x46F186C3u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceDisplay", 0x46F186C3u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceDisplay", 0x773DD3A3u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceDisplay", 0x773DD3A3u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceDisplay", 0x984C27E7u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceDisplay", 0x984C27E7u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceDisplay", 0x9C6EAAD7u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceDisplay", 0x9C6EAAD7u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceDisplay", 0xDBA6C4C4u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceDisplay", 0xDBA6C4C4u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceDisplay", 0xEEDA2E54u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceDisplay", 0xEEDA2E54u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceGe_user", 0x03444EB4u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceGe_user", 0x03444EB4u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceGe_user", 0x05DB22CEu, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceGe_user", 0x05DB22CEu);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceGe_user", 0x1C0D95A6u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceGe_user", 0x1C0D95A6u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceGe_user", 0x1F6752ADu, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceGe_user", 0x1F6752ADu);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceGe_user", 0x4C06E472u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceGe_user", 0x4C06E472u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceGe_user", 0xA4FC06A4u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceGe_user", 0xA4FC06A4u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceGe_user", 0xAB49E76Au, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceGe_user", 0xAB49E76Au);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceGe_user", 0xB287BD61u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceGe_user", 0xB287BD61u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceGe_user", 0xB448EC0Du, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceGe_user", 0xB448EC0Du);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceGe_user", 0xE0D68148u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceGe_user", 0xE0D68148u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceGe_user", 0xE47E40E4u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceGe_user", 0xE47E40E4u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("scePower", 0x04B7766Eu, [](Runtime &, AllegrexContext &ctx) {
        log_hle("scePower", 0x04B7766Eu);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceUsb", 0x586DB82Cu, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceUsb", 0x586DB82Cu);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceUsb", 0xAE5DE6AFu, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceUsb", 0xAE5DE6AFu);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceUsb", 0xC2464FA0u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceUsb", 0xC2464FA0u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceUsb", 0xC572A9C8u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceUsb", 0xC572A9C8u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceRtc", 0xE7C27D1Bu, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceRtc", 0xE7C27D1Bu);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceUtility", 0x0D5BC6D2u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceUtility", 0x0D5BC6D2u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceUtility", 0x1579A159u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceUtility", 0x1579A159u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceUtility", 0x2AD8E239u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceUtility", 0x2AD8E239u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceUtility", 0x34B78343u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceUtility", 0x34B78343u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceUtility", 0x3DFAEBA9u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceUtility", 0x3DFAEBA9u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceUtility", 0x4B85C861u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceUtility", 0x4B85C861u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceUtility", 0x50C4CD57u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceUtility", 0x50C4CD57u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceUtility", 0x67AF3428u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceUtility", 0x67AF3428u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceUtility", 0x8874DBE0u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceUtility", 0x8874DBE0u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceUtility", 0x95FC253Bu, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceUtility", 0x95FC253Bu);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceUtility", 0x9790B33Cu, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceUtility", 0x9790B33Cu);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceUtility", 0x9A1C91D7u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceUtility", 0x9A1C91D7u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceUtility", 0xA5DA2406u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceUtility", 0xA5DA2406u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceUtility", 0xC629AF26u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceUtility", 0xC629AF26u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceUtility", 0xD4B95FFBu, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceUtility", 0xD4B95FFBu);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceUtility", 0xF3F76017u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceUtility", 0xF3F76017u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceUtility", 0xF6269B82u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceUtility", 0xF6269B82u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("InterruptManager", 0xCA04A2B9u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("InterruptManager", 0xCA04A2B9u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("InterruptManager", 0xD61E6961u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("InterruptManager", 0xD61E6961u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("InterruptManager", 0xFB8E22ECu, [](Runtime &, AllegrexContext &ctx) {
        log_hle("InterruptManager", 0xFB8E22ECu);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("IoFileMgrForUser", 0x42EC03ACu, [](Runtime &, AllegrexContext &ctx) {
        log_hle("IoFileMgrForUser", 0x42EC03ACu);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("IoFileMgrForUser", 0x54F5FB11u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("IoFileMgrForUser", 0x54F5FB11u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("IoFileMgrForUser", 0x55F4717Du, [](Runtime &, AllegrexContext &ctx) {
        log_hle("IoFileMgrForUser", 0x55F4717Du);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("IoFileMgrForUser", 0x63632449u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("IoFileMgrForUser", 0x63632449u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("IoFileMgrForUser", 0x6A638D83u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("IoFileMgrForUser", 0x6A638D83u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("IoFileMgrForUser", 0x71B19E77u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("IoFileMgrForUser", 0x71B19E77u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("IoFileMgrForUser", 0x779103A0u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("IoFileMgrForUser", 0x779103A0u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("IoFileMgrForUser", 0x810C4BC3u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("IoFileMgrForUser", 0x810C4BC3u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("IoFileMgrForUser", 0x89AA9906u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("IoFileMgrForUser", 0x89AA9906u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("IoFileMgrForUser", 0xA0B5A7C2u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("IoFileMgrForUser", 0xA0B5A7C2u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("IoFileMgrForUser", 0xACE946E8u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("IoFileMgrForUser", 0xACE946E8u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("IoFileMgrForUser", 0xE23EEC33u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("IoFileMgrForUser", 0xE23EEC33u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("IoFileMgrForUser", 0xFF5940B6u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("IoFileMgrForUser", 0xFF5940B6u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("IoFileMgrForUser", 0x109F50BCu, [](Runtime &, AllegrexContext &ctx) {
        log_hle("IoFileMgrForUser", 0x109F50BCu);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("IoFileMgrForUser", 0x27EB27B8u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("IoFileMgrForUser", 0x27EB27B8u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("IoFileMgrForUser", 0x3251EA56u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("IoFileMgrForUser", 0x3251EA56u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("IoFileMgrForUser", 0x35DBD746u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("IoFileMgrForUser", 0x35DBD746u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("Kernel_Library", 0x092968F4u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("Kernel_Library", 0x092968F4u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("Kernel_Library", 0x5F10D406u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("Kernel_Library", 0x5F10D406u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("LoadExecForUser", 0x05572A5Fu, [](Runtime &, AllegrexContext &ctx) {
        log_hle("LoadExecForUser", 0x05572A5Fu);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("LoadExecForUser", 0x4AC57943u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("LoadExecForUser", 0x4AC57943u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("ModuleMgrForUser", 0x2E0911AAu, [](Runtime &, AllegrexContext &ctx) {
        log_hle("ModuleMgrForUser", 0x2E0911AAu);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("ModuleMgrForUser", 0xD8B73127u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("ModuleMgrForUser", 0xD8B73127u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("ModuleMgrForUser", 0xF0A26395u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("ModuleMgrForUser", 0xF0A26395u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("ModuleMgrForUser", 0x8F2DF740u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("ModuleMgrForUser", 0x8F2DF740u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("ModuleMgrForUser", 0xD1FF982Au, [](Runtime &, AllegrexContext &ctx) {
        log_hle("ModuleMgrForUser", 0xD1FF982Au);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("StdioForUser", 0x172D316Eu, [](Runtime &, AllegrexContext &ctx) {
        log_hle("StdioForUser", 0x172D316Eu);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("StdioForUser", 0xA6BAB2E9u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("StdioForUser", 0xA6BAB2E9u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("StdioForUser", 0xF78BA90Au, [](Runtime &, AllegrexContext &ctx) {
        log_hle("StdioForUser", 0xF78BA90Au);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("SysMemUserForUser", 0x13A5ABEFu, [](Runtime &, AllegrexContext &ctx) {
        log_hle("SysMemUserForUser", 0x13A5ABEFu);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("SysMemUserForUser", 0x237DBD4Fu, [](Runtime &, AllegrexContext &ctx) {
        log_hle("SysMemUserForUser", 0x237DBD4Fu);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("SysMemUserForUser", 0x7591C7DBu, [](Runtime &, AllegrexContext &ctx) {
        log_hle("SysMemUserForUser", 0x7591C7DBu);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("SysMemUserForUser", 0x9D9A5BA1u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("SysMemUserForUser", 0x9D9A5BA1u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("SysMemUserForUser", 0xB6D61D02u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("SysMemUserForUser", 0xB6D61D02u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("SysMemUserForUser", 0xF77D77CBu, [](Runtime &, AllegrexContext &ctx) {
        log_hle("SysMemUserForUser", 0xF77D77CBu);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("ThreadManForUser", 0xCEADEB47u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("ThreadManForUser", 0xCEADEB47u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("ThreadManForUser", 0xD59EAD2Fu, [](Runtime &, AllegrexContext &ctx) {
        log_hle("ThreadManForUser", 0xD59EAD2Fu);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("ThreadManForUser", 0x1FB15A32u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("ThreadManForUser", 0x1FB15A32u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("ThreadManForUser", 0xD6DA4BA1u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("ThreadManForUser", 0xD6DA4BA1u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("ThreadManForUser", 0xDB738F35u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("ThreadManForUser", 0xDB738F35u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("ThreadManForUser", 0xE81CAF8Fu, [](Runtime &, AllegrexContext &ctx) {
        log_hle("ThreadManForUser", 0xE81CAF8Fu);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("ThreadManForUser", 0xEDBA5844u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("ThreadManForUser", 0xEDBA5844u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("ThreadManForUser", 0xEF9E4C70u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("ThreadManForUser", 0xEF9E4C70u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("ThreadManForUser", 0xF475845Du, [](Runtime &, AllegrexContext &ctx) {
        log_hle("ThreadManForUser", 0xF475845Du);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("ThreadManForUser", 0x278C0DF5u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("ThreadManForUser", 0x278C0DF5u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("ThreadManForUser", 0x28B6489Cu, [](Runtime &, AllegrexContext &ctx) {
        log_hle("ThreadManForUser", 0x28B6489Cu);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("ThreadManForUser", 0x349D6D6Cu, [](Runtime &, AllegrexContext &ctx) {
        log_hle("ThreadManForUser", 0x349D6D6Cu);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("ThreadManForUser", 0x383F7BCCu, [](Runtime &, AllegrexContext &ctx) {
        log_hle("ThreadManForUser", 0x383F7BCCu);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("ThreadManForUser", 0x3F53E640u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("ThreadManForUser", 0x3F53E640u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("ThreadManForUser", 0x402FCF22u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("ThreadManForUser", 0x402FCF22u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("ThreadManForUser", 0x446D8DE6u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("ThreadManForUser", 0x446D8DE6u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("ThreadManForUser", 0x4E3A1105u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("ThreadManForUser", 0x4E3A1105u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("ThreadManForUser", 0x55C20A00u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("ThreadManForUser", 0x55C20A00u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("ThreadManForUser", 0x6652B8CAu, [](Runtime &, AllegrexContext &ctx) {
        log_hle("ThreadManForUser", 0x6652B8CAu);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("ThreadManForUser", 0x68DA9E36u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("ThreadManForUser", 0x68DA9E36u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("ThreadManForUser", 0x6D212BACu, [](Runtime &, AllegrexContext &ctx) {
        log_hle("ThreadManForUser", 0x6D212BACu);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("ThreadManForUser", 0x71BC9871u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("ThreadManForUser", 0x71BC9871u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("ThreadManForUser", 0x7E65B999u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("ThreadManForUser", 0x7E65B999u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("ThreadManForUser", 0x812346E4u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("ThreadManForUser", 0x812346E4u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("ThreadManForUser", 0x94AA61EEu, [](Runtime &, AllegrexContext &ctx) {
        log_hle("ThreadManForUser", 0x94AA61EEu);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("ThreadManForUser", 0x9ACE131Eu, [](Runtime &, AllegrexContext &ctx) {
        log_hle("ThreadManForUser", 0x9ACE131Eu);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("ThreadManForUser", 0x9FA03CD3u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("ThreadManForUser", 0x9FA03CD3u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("ThreadManForUser", 0xA66B0120u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("ThreadManForUser", 0xA66B0120u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("ThreadManForUser", 0xAA73C935u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("ThreadManForUser", 0xAA73C935u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("ThreadManForUser", 0xBA6B92E2u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("ThreadManForUser", 0xBA6B92E2u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("ThreadManForUser", 0xBC6FEBC5u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("ThreadManForUser", 0xBC6FEBC5u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("UtilsForUser", 0x6AD345D7u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("UtilsForUser", 0x6AD345D7u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("UtilsForUser", 0x71EC4271u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("UtilsForUser", 0x71EC4271u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("UtilsForUser", 0x79D1C3FAu, [](Runtime &, AllegrexContext &ctx) {
        log_hle("UtilsForUser", 0x79D1C3FAu);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("UtilsForUser", 0x91E4F6A7u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("UtilsForUser", 0x91E4F6A7u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("UtilsForUser", 0x920F104Au, [](Runtime &, AllegrexContext &ctx) {
        log_hle("UtilsForUser", 0x920F104Au);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("UtilsForUser", 0xBFA98062u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("UtilsForUser", 0xBFA98062u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("UtilsForUser", 0x27CC57F0u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("UtilsForUser", 0x27CC57F0u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("UtilsForUser", 0x37FB5C42u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("UtilsForUser", 0x37FB5C42u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("UtilsForUser", 0x3EE30821u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("UtilsForUser", 0x3EE30821u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceSuspendForUser", 0x090CCB3Fu, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceSuspendForUser", 0x090CCB3Fu);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceSuspendForUser", 0x3AEE7261u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceSuspendForUser", 0x3AEE7261u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceSuspendForUser", 0x3E0271D3u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceSuspendForUser", 0x3E0271D3u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceSuspendForUser", 0xA569E425u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceSuspendForUser", 0xA569E425u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceSuspendForUser", 0xEADB1BD7u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceSuspendForUser", 0xEADB1BD7u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceMpeg", 0x0E3C2E9Du, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceMpeg", 0x0E3C2E9Du);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceMpeg", 0x13407F13u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceMpeg", 0x13407F13u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceMpeg", 0x167AFD9Eu, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceMpeg", 0x167AFD9Eu);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceMpeg", 0x21FF80E4u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceMpeg", 0x21FF80E4u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceMpeg", 0x37295ED8u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceMpeg", 0x37295ED8u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceMpeg", 0x42560F23u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceMpeg", 0x42560F23u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceMpeg", 0x4571CC64u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceMpeg", 0x4571CC64u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceMpeg", 0x591A4AA2u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceMpeg", 0x591A4AA2u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceMpeg", 0x606A4649u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceMpeg", 0x606A4649u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceMpeg", 0x611E9E11u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceMpeg", 0x611E9E11u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceMpeg", 0x682A619Bu, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceMpeg", 0x682A619Bu);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceMpeg", 0x740FCCD1u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceMpeg", 0x740FCCD1u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceMpeg", 0x800C44DFu, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceMpeg", 0x800C44DFu);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceMpeg", 0x874624D6u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceMpeg", 0x874624D6u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceMpeg", 0xA780CF7Eu, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceMpeg", 0xA780CF7Eu);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceMpeg", 0xB240A59Eu, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceMpeg", 0xB240A59Eu);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceMpeg", 0xB5F6DC87u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceMpeg", 0xB5F6DC87u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceMpeg", 0xC132E22Fu, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceMpeg", 0xC132E22Fu);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceMpeg", 0xCEB870B1u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceMpeg", 0xCEB870B1u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceMpeg", 0xD7A29F46u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceMpeg", 0xD7A29F46u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceMpeg", 0xD8C5F121u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceMpeg", 0xD8C5F121u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceMpeg", 0xE1CE83A7u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceMpeg", 0xE1CE83A7u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceMpeg", 0xF8DCB679u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceMpeg", 0xF8DCB679u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceMpeg", 0xFE246728u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceMpeg", 0xFE246728u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceUmdUser", 0x46EBB729u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceUmdUser", 0x46EBB729u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceUmdUser", 0x4A9E5E29u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceUmdUser", 0x4A9E5E29u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceUmdUser", 0x6AF9B50Au, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceUmdUser", 0x6AF9B50Au);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceUmdUser", 0x6B4A146Cu, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceUmdUser", 0x6B4A146Cu);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceUmdUser", 0x8EF08FCEu, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceUmdUser", 0x8EF08FCEu);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceUmdUser", 0xAEE7404Du, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceUmdUser", 0xAEE7404Du);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceUmdUser", 0xBD2BDE07u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceUmdUser", 0xBD2BDE07u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceUmdUser", 0xC6183D47u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceUmdUser", 0xC6183D47u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceUmdUser", 0xE83742BAu, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceUmdUser", 0xE83742BAu);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceDmac", 0x617F3FE6u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceDmac", 0x617F3FE6u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceAudio", 0x136CAF51u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceAudio", 0x136CAF51u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceAudio", 0x13F592BCu, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceAudio", 0x13F592BCu);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceAudio", 0x5EC81C55u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceAudio", 0x5EC81C55u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceAudio", 0x6FC46853u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceAudio", 0x6FC46853u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceAudio", 0x95FD0C2Du, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceAudio", 0x95FD0C2Du);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceAudio", 0xB011922Fu, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceAudio", 0xB011922Fu);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceAudio", 0xB7E1D8E7u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceAudio", 0xB7E1D8E7u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceAudio", 0xCB2E439Eu, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceAudio", 0xCB2E439Eu);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceAudio", 0xE2D56B2Du, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceAudio", 0xE2D56B2Du);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceSasCore", 0x019B25EBu, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceSasCore", 0x019B25EBu);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceSasCore", 0x267A6DD2u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceSasCore", 0x267A6DD2u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceSasCore", 0x2C8E6AB3u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceSasCore", 0x2C8E6AB3u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceSasCore", 0x33D4AB37u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceSasCore", 0x33D4AB37u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceSasCore", 0x42778A9Fu, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceSasCore", 0x42778A9Fu);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceSasCore", 0x440CA7D8u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceSasCore", 0x440CA7D8u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceSasCore", 0x50A14DFCu, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceSasCore", 0x50A14DFCu);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceSasCore", 0x5F9529F6u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceSasCore", 0x5F9529F6u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceSasCore", 0x68A46B95u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceSasCore", 0x68A46B95u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceSasCore", 0x74AE582Au, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceSasCore", 0x74AE582Au);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceSasCore", 0x76F01ACAu, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceSasCore", 0x76F01ACAu);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceSasCore", 0x787D04D5u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceSasCore", 0x787D04D5u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceSasCore", 0x99944089u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceSasCore", 0x99944089u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceSasCore", 0x9EC3676Au, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceSasCore", 0x9EC3676Au);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceSasCore", 0xA0CF2FA4u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceSasCore", 0xA0CF2FA4u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceSasCore", 0xA3589D81u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceSasCore", 0xA3589D81u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceSasCore", 0xAD84D37Fu, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceSasCore", 0xAD84D37Fu);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceSasCore", 0xB7660A23u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceSasCore", 0xB7660A23u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceSasCore", 0xCBCD4F79u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceSasCore", 0xCBCD4F79u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceSasCore", 0xD5A229C9u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceSasCore", 0xD5A229C9u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceSasCore", 0xF983B186u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceSasCore", 0xF983B186u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceAtrac3plus", 0x5D268707u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceAtrac3plus", 0x5D268707u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceAtrac3plus", 0x61EB33F5u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceAtrac3plus", 0x61EB33F5u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceAtrac3plus", 0x6A8C3CD5u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceAtrac3plus", 0x6A8C3CD5u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceAtrac3plus", 0x7A20E7AFu, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceAtrac3plus", 0x7A20E7AFu);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceAtrac3plus", 0x7DB31251u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceAtrac3plus", 0x7DB31251u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceAtrac3plus", 0x83BF7AFDu, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceAtrac3plus", 0x83BF7AFDu);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceAtrac3plus", 0x83E85EA0u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceAtrac3plus", 0x83E85EA0u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceAtrac3plus", 0x868120B5u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceAtrac3plus", 0x868120B5u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceAtrac3plus", 0x9AE849A7u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceAtrac3plus", 0x9AE849A7u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceAtrac3plus", 0xE88F759Bu, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceAtrac3plus", 0xE88F759Bu);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceNet", 0x0BF0A3AEu, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceNet", 0x0BF0A3AEu);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceNet", 0x281928A9u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceNet", 0x281928A9u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceNet", 0x39AF39A6u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceNet", 0x39AF39A6u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceNet", 0x89360950u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceNet", 0x89360950u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceNetAdhoc", 0x6F92741Bu, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceNetAdhoc", 0x6F92741Bu);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceNetAdhoc", 0x7F27BB5Eu, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceNetAdhoc", 0x7F27BB5Eu);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceNetAdhoc", 0xA62C6F57u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceNetAdhoc", 0xA62C6F57u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceNetAdhoc", 0xABED3790u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceNetAdhoc", 0xABED3790u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceNetAdhoc", 0xDFE53E03u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceNetAdhoc", 0xDFE53E03u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceNetAdhoc", 0xE1D621D7u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceNetAdhoc", 0xE1D621D7u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceNetAdhocctl", 0x0AD043EDu, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceNetAdhocctl", 0x0AD043EDu);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceNetAdhocctl", 0x20B317A0u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceNetAdhocctl", 0x20B317A0u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceNetAdhocctl", 0x34401D65u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceNetAdhocctl", 0x34401D65u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceNetAdhocctl", 0x6402490Bu, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceNetAdhocctl", 0x6402490Bu);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceNetAdhocctl", 0x75ECD386u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceNetAdhocctl", 0x75ECD386u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceNetAdhocctl", 0x9D689E13u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceNetAdhocctl", 0x9D689E13u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceNetAdhocctl", 0xE26F226Eu, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceNetAdhocctl", 0xE26F226Eu);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceNetAdhocMatching", 0x2A2A1E07u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceNetAdhocMatching", 0x2A2A1E07u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceNetAdhocMatching", 0x32B156B3u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceNetAdhocMatching", 0x32B156B3u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceNetAdhocMatching", 0x5E3D4B79u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceNetAdhocMatching", 0x5E3D4B79u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceNetAdhocMatching", 0x7945ECDAu, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceNetAdhocMatching", 0x7945ECDAu);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceNetAdhocMatching", 0x93EF3843u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceNetAdhocMatching", 0x93EF3843u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceNetAdhocMatching", 0xB58E61B7u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceNetAdhocMatching", 0xB58E61B7u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceNetAdhocMatching", 0xCA5EDA6Fu, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceNetAdhocMatching", 0xCA5EDA6Fu);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceNetAdhocMatching", 0xEA3C6108u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceNetAdhocMatching", 0xEA3C6108u);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceNetAdhocMatching", 0xF16EAF4Fu, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceNetAdhocMatching", 0xF16EAF4Fu);
        ctx.gpr[2] = 0u;
    });
    rt.register_hle("sceWlanDrv", 0xD7763699u, [](Runtime &, AllegrexContext &ctx) {
        log_hle("sceWlanDrv", 0xD7763699u);
        ctx.gpr[2] = 0u;
    });
}
}  // namespace psprecomp

// HLE de los modulos que faltaban: ModuleMgrForUser, sceUtility (guardado,
// dialogos y OSK) y sceMpeg.
//
// sceMpeg decodifica el video con AvcStreamDecoder (AMediaCodec en Android):
// el PSMF se lee directo de assets/pes6.pmf y se ignora el contenido del
// ringbuffer del guest. Si el decoder no esta disponible (o falla) se entregan
// fotogramas negros para que las cinematicas no bloqueen el arranque. El audio
// ATRAC3+ del PSMF (stream privado 0xBD) se demuxa y decodifica a PCM con el
// decoder de PPSSPP; el juego recibe 2048 muestras por sceMpegAtracDecode.
#include "hle_extra.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <future>
#include <fstream>
#include <map>
#include <string>
#include <system_error>
#include <vector>

#include "avc_decoder.hpp"
#include "pmf_audio.hpp"
#include "pmf_demux.hpp"
#include "psprecomp/runtime.hpp"

// `ge_present.cpp` solo se enlaza en los builds con Vulkan (Android). La
// referencia es debil para que PES6_MPEG_TRACE pueda anotar que framebuffer
// presenta el host sin romper el build nativo sin Vulkan.
namespace pes6::ge {
void pes6_ge_get_framebuffer(std::uint32_t &address, std::uint32_t &stride,
                             std::uint32_t &format) __attribute__((weak));
}

namespace psprecomp {

std::uint64_t pes6_now_us();

namespace {

std::uint32_t g_vblank_handler = 0u, g_vblank_arg = 0u, g_vblank_gp = 0u;
std::uint64_t g_vblank_last_us = 0u;

constexpr std::uint32_t kMainModuleId = 1u;
constexpr std::uint32_t kOk = 0u;
constexpr std::uint32_t kErrNoData = 0x80110307u;  // savedata: no hay datos
constexpr std::uint32_t kErrIllegalAddr = 0x80111102u;
constexpr std::uint32_t kMpegEndOfStream = 0x80618001u;

std::uint32_t rd32(Runtime &rt, std::uint32_t address) {
    return rt.memory().load32(address);
}

std::string cstr(Runtime &rt, std::uint32_t address, std::size_t max_length) {
    if (address == 0u) return {};
    return rt.memory().read_c_string(address, max_length);
}

void wr32(Runtime &rt, std::uint32_t address, std::uint32_t value) {
    if (address != 0u) rt.memory().store32(address, value);
}

// Evita que un nombre del guest se salga de assets/ms0.
std::string clean_component(const std::string &value) {
    std::string out;
    for (char c : value) {
        if (c == '/' || c == '\\' || c == ':' || c == '\0') continue;
        out.push_back(c);
    }
    while (!out.empty() && (out.back() == ' ' || out.back() == '.')) out.pop_back();
    if (out == "..") out = "save";
    return out;
}

std::filesystem::path savedata_root() {
    return std::filesystem::path("assets") / "ms0" / "PSP" / "SAVEDATA";
}

std::vector<std::string> savedata_list(const std::string &game) {
    std::vector<std::string> names;
    std::error_code ec;
    const auto root = savedata_root();
    if (!std::filesystem::is_directory(root, ec)) return names;
    for (const auto &entry : std::filesystem::directory_iterator(root, ec)) {
        if (!entry.is_directory()) continue;
        const std::string name = entry.path().filename().string();
        if (name.rfind(game, 0) == 0 && name.size() > game.size()) {
            names.push_back(name.substr(game.size()));
        }
    }
    std::sort(names.begin(), names.end());
    return names;
}

void savedata_fill_name_list(Runtime &rt, std::uint32_t list_ptr,
                             const std::vector<std::string> &names) {
    if (list_ptr == 0u || !rt.memory().contains(list_ptr, 20u * 20u)) return;
    for (std::uint32_t i = 0u; i < 20u; ++i) {
        const std::uint32_t entry = list_ptr + i * 20u;
        rt.memory().zero(entry, 20u);
        if (i >= names.size()) continue;
        const std::string &name = names[i];
        for (std::uint32_t j = 0u; j < 19u && j < name.size(); ++j) {
            rt.memory().store8(entry + j, static_cast<std::uint8_t>(name[j]));
        }
    }
}

void write_fixed(Runtime &rt, std::uint32_t address, const char *text,
                 std::uint32_t size) {
    for (std::uint32_t i = 0u; i < size; ++i) {
        rt.memory().store8(address + i,
                           static_cast<std::uint8_t>(text != nullptr && text[i] ? text[i] : 0));
        if (text != nullptr && text[i] == 0) return;
    }
}

enum class UtilState : std::uint32_t {
    None = 0,
    Init = 1,
    Running = 2,
    Finished = 3,
    Shutdown = 4,
};

std::uint32_t poll_status(UtilState &state) {
    switch (state) {
    case UtilState::None: return 0u;
    case UtilState::Init: state = UtilState::Running; return 2u;
    case UtilState::Running: state = UtilState::Finished; return 3u;
    case UtilState::Finished: return 3u;
    case UtilState::Shutdown: state = UtilState::None; return 4u;
    }
    return 0u;
}

// Dialogos y OSK: se mantienen en estado 2 (visible) un tiempo minimo, para que
// el juego vea al menos algunos frames con el dialogo activo antes de pasar a 3.
constexpr std::uint64_t kMsgDialogMinUs = 400000u;
constexpr std::uint64_t kOskMinUs = 300000u;
std::uint64_t g_msg_start_us = 0u;
std::uint64_t g_osk_start_us = 0u;

std::uint32_t poll_status_timed(UtilState &state, std::uint64_t start_us,
                                std::uint64_t min_us) {
    switch (state) {
    case UtilState::None: return 0u;
    case UtilState::Init: state = UtilState::Running; return 2u;
    case UtilState::Running:
        if (pes6_now_us() - start_us >= min_us) {
            state = UtilState::Finished;
            return 3u;
        }
        return 2u;
    case UtilState::Finished: return 3u;
    case UtilState::Shutdown: return 4u;
    }
    return 0u;
}

// ---- guardado (sceUtilitySavedata*) ---------------------------------------

UtilState g_savedata_state = UtilState::None;

void savedata_write(Runtime &rt, const std::filesystem::path &file,
                    std::uint32_t buffer, std::uint32_t size) {
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    if (!out) {
        std::fprintf(stderr, "[hle] savedata: no se puede escribir %s\n", file.c_str());
        return;
    }
    if (buffer != 0u && size != 0u) {
        if (const auto *src = rt.memory().raw_pointer(buffer, size)) {
            out.write(reinterpret_cast<const char *>(src), size);
        }
    }
    std::fprintf(stderr, "[hle] savedata: escrito %s (%u B)\n", file.c_str(), size);
}

void append16(std::vector<std::uint8_t> &out, std::uint16_t value) {
    out.push_back(static_cast<std::uint8_t>(value));
    out.push_back(static_cast<std::uint8_t>(value >> 8u));
}

void append32(std::vector<std::uint8_t> &out, std::uint32_t value) {
    for (int i = 0; i < 4; ++i) out.push_back(static_cast<std::uint8_t>(value >> (8 * i)));
}

void savedata_write_sfo(Runtime &rt, const std::filesystem::path &dir,
                        std::uint32_t params) {
    // PspUtilitySavedataSFOParam esta en params + 128.
    const std::string title = cstr(rt, params + 128u, 128u);
    const std::string savedata_title = cstr(rt, params + 256u, 128u);
    const std::string detail = cstr(rt, params + 384u, 1024u);
    const std::uint32_t parental = rd32(rt, params + 1408u) & 0xFFu;

    struct Entry { const char *key; std::string value; };
    const Entry entries[] = {
        {"TITLE", title.empty() ? "PES 6" : title},
        {"SAVEDATA_TITLE", savedata_title.empty() ? "PES 6" : savedata_title},
        {"SAVEDATA_DETAIL", detail},
        {"CATEGORY", "MS"},
    };

    std::vector<std::uint8_t> key_table;
    std::vector<std::uint8_t> data_table;
    struct Offset { std::uint16_t key; std::uint32_t len; std::uint32_t off; };
    std::vector<Offset> offsets;
    for (const auto &entry : entries) {
        const std::uint16_t key_off = static_cast<std::uint16_t>(key_table.size());
        for (const char *p = entry.key; *p; ++p) key_table.push_back(static_cast<std::uint8_t>(*p));
        key_table.push_back(0);
        const std::uint32_t data_off = static_cast<std::uint32_t>(data_table.size());
        for (char c : entry.value) data_table.push_back(static_cast<std::uint8_t>(c));
        data_table.push_back(0);
        while (data_table.size() % 4u != 0u) data_table.push_back(0);
        offsets.push_back({key_off, static_cast<std::uint32_t>(entry.value.size() + 1u), data_off});
    }
    while (key_table.size() % 4u != 0u) key_table.push_back(0);

    const std::uint32_t count = static_cast<std::uint32_t>(offsets.size());
    const std::uint32_t key_off = 20u + 16u * count;
    const std::uint32_t data_off = key_off + static_cast<std::uint32_t>(key_table.size());

    std::vector<std::uint8_t> out = {0, 'P', 'S', 'F'};
    append32(out, 0x00000101u);
    append32(out, key_off);
    append32(out, data_off);
    append32(out, count);
    for (const auto &entry : offsets) {
        append16(out, entry.key);
        append16(out, 0x0204u);  // UTF-8
        append32(out, entry.len);
        append32(out, entry.len);
        append32(out, entry.off);
    }
    out.insert(out.end(), key_table.begin(), key_table.end());
    out.insert(out.end(), data_table.begin(), data_table.end());
    // PARENTAL_LEVEL (formato entero) se omite: el juego no lo necesita para
    // cargar; se guarda en el SFO solo si se quiere validar en el VSH.

    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    std::ofstream f(dir / "PARAM.SFO", std::ios::binary | std::ios::trunc);
    if (f) {
        f.write(reinterpret_cast<const char *>(out.data()),
                static_cast<std::streamsize>(out.size()));
        std::fprintf(stderr, "[hle] savedata: PARAM.SFO (%zu B, parental=%u)\n",
                     out.size(), parental);
    }
}

void savedata_write_file_data(Runtime &rt, const std::filesystem::path &dir,
                              const char *name, std::uint32_t params,
                              std::uint32_t field_offset) {
    const std::uint32_t buf = rd32(rt, params + field_offset);
    const std::uint32_t size = rd32(rt, params + field_offset + 8u);
    if (size == 0u || buf == 0u) return;
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    std::ofstream out(dir / name, std::ios::binary | std::ios::trunc);
    if (!out) return;
    if (const auto *src = rt.memory().raw_pointer(buf, size)) {
        out.write(reinterpret_cast<const char *>(src), size);
        std::fprintf(stderr, "[hle] savedata: %s (%u B)\n", name, size);
    }
}

void savedata_read(Runtime &rt, const std::filesystem::path &file,
                   std::uint32_t buffer, std::uint32_t buffer_size,
                   std::uint32_t size_out, std::uint32_t *result) {
    std::error_code ec;
    const auto total = std::filesystem::file_size(file, ec);
    if (ec) {
        *result = kErrNoData;
        std::fprintf(stderr, "[hle] savedata: no existe %s\n", file.c_str());
        return;
    }
    std::uint32_t copy = static_cast<std::uint32_t>(
        std::min<std::uint64_t>(total, buffer_size));
    if (buffer != 0u && copy != 0u) {
        if (auto *dst = rt.memory().raw_pointer(buffer, copy)) {
            std::ifstream in(file, std::ios::binary);
            in.read(reinterpret_cast<char *>(dst), copy);
        } else {
            copy = 0u;
        }
    }
    wr32(rt, size_out, copy);
    *result = kOk;
    std::fprintf(stderr, "[hle] savedata: leido %s (%u B)\n", file.c_str(), copy);
}

void savedata_init_start(Runtime &rt, AllegrexContext &ctx) {
    const std::uint32_t params = ctx.gpr[4];
    if (params == 0u) { ctx.gpr[2] = kErrIllegalAddr; return; }

    const std::uint32_t mode = rd32(rt, params + 48u);
    const std::string game = clean_component(cstr(rt, params + 60u, 13u));
    const std::string save = clean_component(cstr(rt, params + 76u, 20u));
    std::string file_name = clean_component(cstr(rt, params + 100u, 13u));
    if (file_name.empty()) file_name = "DATA.BIN";

    const std::uint32_t data_buf = rd32(rt, params + 116u);
    const std::uint32_t data_buf_size = rd32(rt, params + 120u);
    const std::uint32_t data_size = rd32(rt, params + 124u);

    const std::string dir_name = game + save;
    const auto dir = savedata_root() / (dir_name.empty() ? "PES6" : dir_name);
    const auto file = dir / file_name;

    std::uint32_t result = kOk;
    const bool save_mode = mode == 1u || mode == 3u ||
                           mode == 13u || mode == 14u || mode == 17u || mode == 18u;
    const bool load_mode = mode == 0u || mode == 2u || mode == 15u || mode == 16u;
    const bool delete_mode = mode == 9u || mode == 10u ||
                             mode == 19u || mode == 20u || mode == 21u;
    const bool list_mode = mode == 4u || mode == 5u || mode == 6u ||
                           mode == 7u || mode == 11u || mode == 12u;
    const bool size_mode = mode == 8u || mode == 22u;

    if (save_mode) {
        savedata_write(rt, file, data_buf, data_size ? data_size : data_buf_size);
        savedata_write_sfo(rt, dir, params);
        savedata_write_file_data(rt, dir, "ICON0.PNG", params, 1412u);
        savedata_write_file_data(rt, dir, "ICON1.PMF", params, 1428u);
        savedata_write_file_data(rt, dir, "PIC1.PNG", params, 1444u);
        savedata_write_file_data(rt, dir, "SND0.AT3", params, 1460u);
    } else if (load_mode) {
        savedata_read(rt, file, data_buf, data_buf_size, params + 124u, &result);
    } else if (delete_mode) {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
        std::fprintf(stderr, "[hle] savedata: borrado %s%s\n", dir.c_str(),
                     ec ? " (error)" : "");
    } else if (list_mode) {
        const auto names = savedata_list(game);
        const std::uint32_t name_list = rd32(rt, params + 96u);
        if (name_list != 0u) savedata_fill_name_list(rt, name_list, names);
        if (mode == 11u) {
            const std::uint32_t id_list = rd32(rt, params + 1524u);
            if (id_list != 0u && rt.memory().contains(id_list, 12u)) {
                const std::uint32_t max_count = rd32(rt, id_list);
                const std::uint32_t entries = rd32(rt, id_list + 8u);
                const std::uint32_t count = std::min<std::uint32_t>(
                    max_count, static_cast<std::uint32_t>(names.size()));
                for (std::uint32_t i = 0u; i < count; ++i) {
                    const std::uint32_t entry = entries + i * 72u;
                    if (!rt.memory().contains(entry, 72u)) break;
                    rt.memory().zero(entry, 72u);
                    for (std::uint32_t j = 0u; j < 19u && j < names[i].size(); ++j) {
                        rt.memory().store8(entry + 52u + j,
                                           static_cast<std::uint8_t>(names[i][j]));
                    }
                }
                wr32(rt, id_list + 4u, count);
            }
        }
        if (mode == 12u) {
            const std::uint32_t file_list = rd32(rt, params + 1528u);
            if (file_list != 0u && rt.memory().contains(file_list, 36u)) {
                const std::uint32_t max_normal = rd32(rt, file_list + 4u);
                const std::uint32_t entries = rd32(rt, file_list + 28u);
                std::vector<std::pair<std::string, std::uint64_t>> files;
                std::error_code ec;
                if (std::filesystem::is_directory(dir, ec)) {
                    for (const auto &entry : std::filesystem::directory_iterator(dir, ec)) {
                        if (entry.is_regular_file()) {
                            files.emplace_back(entry.path().filename().string(),
                                               static_cast<std::uint64_t>(
                                                   std::filesystem::file_size(entry.path(), ec)));
                        }
                    }
                }
                std::sort(files.begin(), files.end());
                const std::uint32_t count = std::min<std::uint32_t>(
                    max_normal, static_cast<std::uint32_t>(files.size()));
                for (std::uint32_t i = 0u; i < count; ++i) {
                    const std::uint32_t entry = entries + i * 80u;
                    if (!rt.memory().contains(entry, 80u)) break;
                    rt.memory().zero(entry, 80u);
                    rt.memory().store32(entry + 0u, 0x11u);  // regular file
                    const std::uint64_t size = files[i].second;
                    rt.memory().store32(entry + 8u, static_cast<std::uint32_t>(size));
                    rt.memory().store32(entry + 12u, static_cast<std::uint32_t>(size >> 32u));
                    for (std::uint32_t j = 0u; j < 15u && j < files[i].first.size(); ++j) {
                        rt.memory().store8(entry + 64u + j,
                                           static_cast<std::uint8_t>(files[i].first[j]));
                    }
                }
                wr32(rt, file_list + 16u, count);
            }
        }
        std::fprintf(stderr, "[hle] savedata list mode=%u game='%s': %zu\n",
                     mode, game.c_str(), names.size());
    } else if (size_mode) {
        const std::uint32_t info = rd32(rt, params + 1532u);
        if (info != 0u && rt.memory().contains(info, 60u)) {
            rt.memory().zero(info, 60u);
            wr32(rt, info + 16u, 0x800u);   // sector size
            wr32(rt, info + 20u, 0x8000u);  // free sectors (16 MiB)
            wr32(rt, info + 24u, 0x8000u);  // free KB
            write_fixed(rt, info + 28u, "32768", 8u);
            const std::uint32_t needed = (data_size + 1023u) / 1024u;
            wr32(rt, info + 36u, needed);
            char text[16];
            std::snprintf(text, sizeof text, "%u", needed);
            write_fixed(rt, info + 40u, text, 8u);
            wr32(rt, info + 48u, needed);
            write_fixed(rt, info + 52u, text, 8u);
        }
        std::fprintf(stderr, "[hle] savedata sizes mode=%u\n", mode);
    } else {
        // FILES y modos no usados: se aceptan sin datos.
        std::fprintf(stderr, "[hle] savedata: modo %u sin lista implementada\n", mode);
    }

    wr32(rt, params + 28u, result);  // base.result
    g_savedata_state = UtilState::Init;
    std::fprintf(stderr,
                 "[hle] savedata init mode=%u game='%s' save='%s' file='%s' "
                 "buf=0x%08X size=%u/%u -> %s\n",
                 mode, game.c_str(), save.c_str(), file_name.c_str(), data_buf,
                 data_size, data_buf_size, dir.c_str());
    ctx.gpr[2] = result;
}

// ---- dialogos y teclado ---------------------------------------------------

UtilState g_msg_state = UtilState::None;
UtilState g_osk_state = UtilState::None;

void msg_dialog_init(Runtime &rt, AllegrexContext &ctx) {
    const std::uint32_t params = ctx.gpr[4];
    if (params != 0u) {
        wr32(rt, params + 28u, kOk);
        const std::uint32_t mode = rd32(rt, params + 48u);
        const std::uint32_t options = rd32(rt, params + 56u);
        // pspUtilityMsgDialogParams.buttonPressed: 1 = Si/OK, 2 = No. En los
        // dialogos Si/No (opcion 0x10) se elige el valor por defecto del juego.
        const bool yes_no = (options & 0x10u) != 0u;
        const bool default_no = yes_no && (options & 0x100u) != 0u;
        wr32(rt, params + 60u, default_no ? 2u : 1u);
        std::fprintf(stderr, "[hle] MsgDialog init mode=%u opciones=0x%X\n", mode, options);
    }
    g_msg_start_us = pes6_now_us();
    g_msg_state = UtilState::Init;
    ctx.gpr[2] = kOk;
}

void osk_init(Runtime &rt, AllegrexContext &ctx) {
    const std::uint32_t params = ctx.gpr[4];
    if (params != 0u) {
        wr32(rt, params + 28u, kOk);
        const std::uint32_t count = rd32(rt, params + 48u);
        const std::uint32_t data = rd32(rt, params + 52u);
        for (std::uint32_t i = 0u; i < std::min(count, 8u); ++i) {
            const std::uint32_t entry = data + i * 52u;
            wr32(rt, entry + 36u, 0u);  // outtextlength
            wr32(rt, entry + 44u, 1u);  // result: cancelado
            const std::uint32_t out = rd32(rt, entry + 40u);
            if (out != 0u) {
                rt.memory().store16(out, 0u);
            }
        }
        std::fprintf(stderr, "[hle] OSK init (%u campos)\n", count);
    }
    g_osk_start_us = pes6_now_us();
    g_osk_state = UtilState::Init;
    ctx.gpr[2] = kOk;
}

// ---- ModuleMgrForUser -----------------------------------------------------

struct OverlayModule {
    std::string name;
    std::uint32_t base = 0;
    std::uint32_t end = 0;
};

std::map<std::uint32_t, OverlayModule> g_overlay_modules;  // uid -> modulo
std::uint32_t g_next_module_uid = 0x2000u;

void install_module_mgr(Runtime &rt) {
    // sceKernelGetModuleId()
    rt.register_hle("ModuleMgrForUser", 0xF0A26395u,
                    [](Runtime &, AllegrexContext &c) { c.gpr[2] = kMainModuleId; });

    // sceKernelGetModuleIdByAddress(addr)
    rt.register_hle("ModuleMgrForUser", 0xD8B73127u,
                    [](Runtime &, AllegrexContext &c) {
                        const std::uint32_t addr = c.gpr[4];
                        for (const auto &[uid, module] : g_overlay_modules) {
                            if (addr >= module.base && addr < module.end) {
                                c.gpr[2] = uid;
                                return;
                            }
                        }
                        c.gpr[2] = (addr >= 0x08804000u && addr < 0x09C0C000u)
                                       ? kMainModuleId
                                       : kErrIllegalAddr;
                    });

    // sceKernelStopModule(uid, arglen, argp, modres, option)
    rt.register_hle("ModuleMgrForUser", 0xD1FF982Au,
                    [](Runtime &rt, AllegrexContext &c) {
                        const std::uint32_t uid = c.gpr[4];
                        if (uid != kMainModuleId) g_overlay_modules.erase(uid);
                        wr32(rt, c.gpr[7], kOk);
                        c.gpr[2] = kOk;
                    });

    // sceKernelUnloadModule(uid)
    rt.register_hle("ModuleMgrForUser", 0x2E0911AAu,
                    [](Runtime &, AllegrexContext &c) {
                        if (c.gpr[4] != kMainModuleId) g_overlay_modules.erase(c.gpr[4]);
                        c.gpr[2] = kOk;
                    });

    // sceKernelStopUnloadSelfModuleWithStatus(exit, arglen, argp, modres, opt)
    rt.register_hle("ModuleMgrForUser", 0x8F2DF740u,
                    [](Runtime &rt, AllegrexContext &c) {
                        wr32(rt, c.gpr[7], kOk);
                        std::fprintf(stderr, "[hle] StopUnloadSelfModule exit=%u\n",
                                     c.gpr[4]);
                        rt.stop("StopUnloadSelfModuleWithStatus");
                        c.gpr[2] = kOk;
                    });
}

// ---- sceUtility -----------------------------------------------------------

void install_utility(Runtime &rt) {
    // Guardado
    rt.register_hle("sceUtility", 0x50C4CD57u, savedata_init_start);
    rt.register_hle("sceUtility", 0x8874DBE0u,
                    [](Runtime &, AllegrexContext &c) {
                        c.gpr[2] = poll_status(g_savedata_state);
                    });
    // ShutdownStart: el estado pasa a SHUTDOWN (4) un sondeo y despues a NONE (0).
    rt.register_hle("sceUtility", 0xD4B95FFBu,
                    [](Runtime &, AllegrexContext &c) {
                        g_savedata_state = UtilState::Shutdown;
                        c.gpr[2] = kOk;
                    });
    // Update: la operacion ya se hizo en InitStart; solo avanza a FINISHED.
    rt.register_hle("sceUtility", 0x9790B33Cu,
                    [](Runtime &, AllegrexContext &c) {
                        if (g_savedata_state == UtilState::Init ||
                            g_savedata_state == UtilState::Running) {
                            g_savedata_state = UtilState::Finished;
                        }
                        c.gpr[2] = kOk;
                    });

    // Dialogo de mensaje
    rt.register_hle("sceUtility", 0x2AD8E239u, msg_dialog_init);
    rt.register_hle("sceUtility", 0x9A1C91D7u,
                    [](Runtime &, AllegrexContext &c) {
                        c.gpr[2] = poll_status_timed(g_msg_state, g_msg_start_us, kMsgDialogMinUs);
                    });
    rt.register_hle("sceUtility", 0x95FC253Bu,
                    [](Runtime &, AllegrexContext &c) { c.gpr[2] = kOk; });
    rt.register_hle("sceUtility", 0x67AF3428u,
                    [](Runtime &, AllegrexContext &c) {
                        // MsgDialog: tras shutdown el estado vuelve a NONE (0).
                        g_msg_state = UtilState::None;
                        c.gpr[2] = kOk;
                    });

    // Teclado en pantalla
    rt.register_hle("sceUtility", 0xF6269B82u, osk_init);
    rt.register_hle("sceUtility", 0xF3F76017u,
                    [](Runtime &, AllegrexContext &c) {
                        c.gpr[2] = poll_status_timed(g_osk_state, g_osk_start_us, kOskMinUs);
                    });
    rt.register_hle("sceUtility", 0x4B85C861u,
                    [](Runtime &, AllegrexContext &c) { c.gpr[2] = kOk; });
    rt.register_hle("sceUtility", 0x3DFAEBA9u,
                    [](Runtime &, AllegrexContext &c) {
                        // OSK: tras shutdown se vuelve a NONE (0).
                        g_osk_state = UtilState::None;
                        c.gpr[2] = kOk;
                    });

    // Parametros del sistema. PAL/ingles por defecto.
    rt.register_hle("sceUtility", 0xA5DA2406u,
                    [](Runtime &rt, AllegrexContext &c) {
                        const std::uint32_t id = c.gpr[4];
                        std::uint32_t value = 0u;
                        switch (id) {
                        case 4u: value = 2u; break;  // date: DDMMYYYY
                        case 5u: value = 0u; break;  // time: 24h
                        case 8u: value = 1u; break;  // language: English
                        case 9u: value = 0u; break;  // O confirma
                        default: value = 0u; break;
                        }
                        wr32(rt, c.gpr[5], value);
                        c.gpr[2] = kOk;
                    });
    rt.register_hle("sceUtility", 0x34B78343u,
                    [](Runtime &rt, AllegrexContext &c) {
                        const std::uint32_t id = c.gpr[4];
                        const std::uint32_t dst = c.gpr[5];
                        const std::uint32_t size = c.gpr[6];
                        if (id == 1u && dst != 0u && size != 0u) {
                            const char name[] = "PES6";
                            for (std::uint32_t i = 0u; i < size; ++i) {
                                rt.memory().store8(dst + i,
                                                   static_cast<std::uint8_t>(
                                                       i < sizeof(name) - 1u ? name[i] : 0u));
                            }
                        }
                        c.gpr[2] = kOk;
                    });

    // Modulos de utilidad opcionales.
    for (std::uint32_t nid : {0x0D5BC6D2u, 0x1579A159u, 0xC629AF26u}) {
        rt.register_hle("sceUtility", nid,
                        [](Runtime &, AllegrexContext &c) { c.gpr[2] = kOk; });
    }
}

// ---- sceMpeg (decoder nulo) ----------------------------------------------

struct MpegState {
    bool initialized = false;
    std::uint32_t width = 512u;
    std::uint32_t frame = 0u;
};
MpegState g_mpeg;

// Decoder real (hilo propio). Se recrea en cada RegistStream de video.
constexpr const char *kPmfPath = "assets/pes6.pmf";
constexpr int kFirstFrameWaitMs = 250;  // arranque de MediaCodec
constexpr int kFrameWaitMs = 8;         // luego no se bloquea el scheduler
AvcStreamDecoder g_avc;
std::size_t g_au_index = 0u;
AvcFrame g_last_frame;
bool g_have_last_frame = false;

// Audio ATRAC3+ del PMF: se decodifica entero a PCM en un hilo.
constexpr std::uint32_t kAtracSamples = 2048u;                 // por AU
constexpr std::uint32_t kAtracOutBytes = kAtracSamples * 4u;   // s16 estereo
struct MpegAudio {
    std::future<void> pending;
    std::vector<std::int16_t> pcm;   // L,R entrelazado
    std::size_t au_count = 0;
    std::size_t au_index = 0;        // proximo GetAtracAu
    std::size_t decode_index = 0;    // proximo AtracDecode
    bool started = false;
};
MpegAudio g_aud;

void audio_start() {
    if (g_aud.pending.valid()) g_aud.pending.wait();
    g_aud.pcm.clear();
    g_aud.au_count = g_aud.au_index = g_aud.decode_index = 0u;
    g_aud.started = true;
    g_aud.pending = std::async(std::launch::async, [] {
        PmfVideo v;
        std::string error;
        if (!pmf_demux_file(kPmfPath, v, error)) {
            std::fprintf(stderr, "[mpeg] audio: %s\n", error.c_str());
            return;
        }
        std::vector<std::int16_t> pcm;
        if (!pmf_decode_atrac(v.atrac_blocks.data(), v.atrac_block_count,
                              v.atrac_block_size, pcm)) {
            std::fprintf(stderr, "[mpeg] audio: ATRAC3+ no decodificable\n");
            return;
        }
        g_aud.pcm = std::move(pcm);
        g_aud.au_count = (g_aud.pcm.size() / 2u + kAtracSamples - 1u) / kAtracSamples;
        std::fprintf(stderr, "[mpeg] audio ATRAC3+ listo: %zu AU\n", g_aud.au_count);
    });
}

// Espera al hilo (solo la primera vez) y dice si hay audio real.
bool audio_ready() {
    if (g_aud.pending.valid()) g_aud.pending.wait();
    return g_aud.au_count != 0u;
}

void audio_stop() {
    if (g_aud.pending.valid()) g_aud.pending.wait();
    g_aud.pcm.clear();
    g_aud.au_count = g_aud.au_index = g_aud.decode_index = 0u;
    g_aud.started = false;
}

bool avc_active() { return g_avc.active(); }

// ---- traza de diagnostico del video (PES6_MPEG_TRACE=1) -------------------
bool mpeg_trace_enabled() {
    static const bool enabled = [] {
        const char *v = std::getenv("PES6_MPEG_TRACE");
        return v != nullptr && v[0] != '\0' && v[0] != '0';
    }();
    return enabled;
}

void avc_start() {
    g_au_index = 0u;
    g_have_last_frame = false;
    if (g_avc.start(kPmfPath)) {
        std::fprintf(stderr, "[hle] sceMpeg: decodificando %s (%zu AU)\n", kPmfPath,
                     g_avc.au_count());
        if (mpeg_trace_enabled())
            std::fprintf(stderr, "[mpeg-trace] AvcStart %s au=%zu dec=%ux%u active=%d\n",
                         kPmfPath, g_avc.au_count(), g_avc.width(), g_avc.height(),
                         int(g_avc.active()));
    } else {
        // TODO(video): si AMediaCodec no arranca en el dispositivo, el juego
        // recibe fotogramas negros: se oye el ATRAC3+ pero no hay imagen.
        // Con PES6_MPEG_TRACE=1 cada AvcDecode sale con `src=black`.
        std::fprintf(stderr,
                     "[hle] sceMpeg: sin decoder real; se usan fotogramas negros\n");
        if (mpeg_trace_enabled())
            std::fprintf(stderr, "[mpeg-trace] AvcStart FALLO: solo audio\n");
    }
}

void avc_stop() {
    g_avc.stop();
    g_have_last_frame = false;
}
std::uint32_t g_mpeg_packets = 0u;
std::uint32_t g_mpeg_used = 0u;
std::uint32_t g_mpeg_ring = 0u;
// Acceso a campos del ringbuffer guest (+4 read, +8 writePos, +12 avail).


constexpr std::uint32_t kMpegMagic = 0x50455336u;  // "PES6"
constexpr std::uint32_t kFrameHeight = 272u;
constexpr std::uint32_t kMaxFrames = 900u;         // ~30 s a 30 fps
// PTS del primer AU de video del PMF de PES 6 (90000 = 1,0 s en 90 kHz). El
// juego compara el PTS de video con el del audio (+-2 frames) para decidir si
// copia el fotograma a la pantalla; los PTS del PSMF solo constan por paquete
// (saltos de ~0,5 s por AU), asi que se usa una linea uniforme de 29,97 fps.
constexpr std::int64_t kVideoStartPts = 90000;

// Escribe un fotograma RGBA8888 en el buffer del guest (stride = frame_width
// pixeles). Es el formato por defecto de sceMpegAvcDecode (no se importa
// sceMpegAvcDecodeMode).
void write_rgba_frame(Runtime &rt, std::uint32_t buffer, std::uint32_t frame_width,
                      const AvcFrame &f) {
    if (buffer == 0u || f.rgba.empty()) return;
    if (frame_width == 0u || frame_width > 2048u) frame_width = f.width;
    const std::uint32_t cols = std::min(f.width, frame_width);
    for (std::uint32_t y = 0; y < f.height; ++y) {
        const std::uint32_t dst = buffer + y * frame_width * 4u;
        const std::uint8_t *src = f.rgba.data() + std::size_t(y) * f.width * 4u;
        if (auto *p = rt.memory().raw_pointer(dst, cols * 4u)) {
            std::memcpy(p, src, cols * 4u);
        } else {
            for (std::uint32_t x = 0; x < cols; ++x) {
                std::uint32_t px;
                std::memcpy(&px, src + x * 4u, 4u);
                rt.memory().store32(dst + x * 4u, px);
            }
        }
    }
}

void write_black_rgba(Runtime &rt, std::uint32_t buffer, std::uint32_t frame_width) {
    AvcFrame black;
    black.width = 480u;
    black.height = kFrameHeight;
    black.rgba.assign(std::size_t(black.width) * black.height * 4u, 0u);
    for (std::size_t i = 3; i < black.rgba.size(); i += 4) black.rgba[i] = 255u;
    write_rgba_frame(rt, buffer, frame_width, black);
}

// ---- resumen de pixeles para la traza ------------------------------------
struct PixelStats {
    std::uint32_t nonzero = 0u;
    std::uint32_t total = 0u;
    std::uint32_t first_value = 0u;
    std::uint32_t first_x = 0u;
    std::uint32_t first_y = 0u;
    bool has_first = false;
    std::uint64_t hash = 1469598103934665603ull;
};

// Recorre `height` filas de `stride` pixeles RGBA en `address` y resume lo que
// hay. Solo se llama con PES6_MPEG_TRACE=1: distingue un fotograma real de un
// buffer negro y un framebuffer de video ya copiado de uno sin tocar.
PixelStats scan_pixels(Runtime &rt, std::uint32_t address, std::uint32_t width,
                       std::uint32_t height, std::uint32_t stride) {
    PixelStats st;
    if (address == 0u || width == 0u || height == 0u || stride < width) return st;
    st.total = width * height;
    const std::uint64_t span = std::uint64_t(stride) * height * 4u;
    if (span == 0u || span > 0x2000000u) return st;
    const std::uint8_t *base = rt.memory().raw_pointer(address, std::size_t(span));
    for (std::uint32_t y = 0; y < height; ++y) {
        for (std::uint32_t x = 0; x < width; ++x) {
            const std::uint64_t at = (std::uint64_t(y) * stride + x) * 4u;
            std::uint32_t px = 0u;
            if (base != nullptr) {
                std::memcpy(&px, base + std::size_t(at), 4u);
            } else if (address + at + 4u <= 0xFFFFFFFFull &&
                       rt.memory().contains(std::uint32_t(address + at), 4u)) {
                px = rt.memory().load32(std::uint32_t(address + at));
            } else {
                continue;
            }
            if ((px & 0x00FFFFFFu) != 0u) {
                ++st.nonzero;
                if (!st.has_first) {
                    st.has_first = true;
                    st.first_x = x;
                    st.first_y = y;
                    st.first_value = px;
                }
            }
            st.hash = (st.hash ^ px) * 1099511628211ull;
        }
    }
    return st;
}

void trace_pixels(const char *tag, const PixelStats &st) {
    if (st.has_first) {
        std::fprintf(stderr, " %s=%u/%u first=(%u,%u)=0x%08X hash=%016llx", tag,
                     st.nonzero, st.total, st.first_x, st.first_y, st.first_value,
                     static_cast<unsigned long long>(st.hash));
    } else {
        std::fprintf(stderr, " %s=%u/%u first=-", tag, st.nonzero, st.total);
    }
}

// Framebuffer que el host va a presentar (lo dejo sceDisplaySetFrameBuf) y
// muestra de la VRAM: si trae pixeles, el hilo `psmf display` del juego ya
// copio el fotograma con sceDmacMemcpy y el problema esta solo al presentar.
void trace_present_state(Runtime &rt) {
    std::uint32_t address = 0u, stride = 0u, format = 0u;
    if (::pes6::ge::pes6_ge_get_framebuffer == nullptr) {
        std::fprintf(stderr, " fb=?");
        return;
    }
    ::pes6::ge::pes6_ge_get_framebuffer(address, stride, format);
    std::fprintf(stderr, " fb=0x%08X stride=%u fmt=%u", address, stride, format);
    if (stride == 0u) return;
    if (format != 3u) {
        // El video siempre se presenta en 8888; no inspeccionar 16 bpp.
        std::fprintf(stderr, " vram=-(fmt%u)", format);
        return;
    }
    const std::uint32_t width = std::min(stride, 512u);
    trace_pixels("vram", scan_pixels(rt, address, width, kFrameHeight, stride));
}

enum class FrameSource { Decoded, Repeated, Black };

const char *frame_source_name(FrameSource s) {
    switch (s) {
        case FrameSource::Decoded: return "decoded";
        case FrameSource::Repeated: return "repeat";
        case FrameSource::Black: return "black";
    }
    return "?";
}

// Entrega el siguiente fotograma decodificado; si el decoder va retrasado
// repite el ultimo (o negro) para no parar al juego. Devuelve el origen para
// que la traza distinga "no hay imagen decodificada" de "no se presenta".
FrameSource deliver_frame(Runtime &rt, std::uint32_t buffer, std::uint32_t frame_width) {
    AvcFrame f;
    bool decoded = false;
    if (avc_active() &&
        g_avc.pop_frame(f, g_have_last_frame ? kFrameWaitMs : kFirstFrameWaitMs)) {
        g_last_frame = std::move(f);
        g_have_last_frame = true;
        decoded = true;
    }
    if (g_have_last_frame) {
        write_rgba_frame(rt, buffer, frame_width, g_last_frame);
        return decoded ? FrameSource::Decoded : FrameSource::Repeated;
    }
    write_black_rgba(rt, buffer, frame_width);
    return FrameSource::Black;
}

void install_mpeg(Runtime &rt) {
    rt.register_hle("sceMpeg", 0x682A619Bu,  // sceMpegInit
                    [](Runtime &, AllegrexContext &c) {
                        g_mpeg = MpegState{};
                        g_mpeg.initialized = true;
                        c.gpr[2] = kOk;
                    });
    rt.register_hle("sceMpeg", 0x874624D6u,  // sceMpegFinish
                    [](Runtime &, AllegrexContext &c) {
                        g_mpeg.initialized = false;
                        avc_stop();
                        audio_stop();
                        c.gpr[2] = kOk;
                    });
    rt.register_hle("sceMpeg", 0xC132E22Fu,  // sceMpegQueryMemSize
                    [](Runtime &, AllegrexContext &c) { c.gpr[2] = 0x20000u; });
    rt.register_hle("sceMpeg", 0xD7A29F46u,  // RingbufferQueryMemSize
                    [](Runtime &, AllegrexContext &c) {
                        const std::uint32_t packets = std::max(1u, c.gpr[4]);
                        c.gpr[2] = packets * 0x800u + 0x1000u;
                    });
    rt.register_hle("sceMpeg", 0xD8C5F121u,  // sceMpegCreate
                    [](Runtime &rt, AllegrexContext &c) {
                        if (c.gpr[4] != 0u) rt.memory().store32(c.gpr[4], kMpegMagic);
                        const std::uint32_t width = c.gpr[8];
                        g_mpeg.width = (width >= 128u && width <= 1024u) ? width : 512u;
                        g_mpeg.frame = 0u;
                        g_mpeg.initialized = true;
                        std::fprintf(stderr, "[hle] sceMpegCreate width=%u\n",
                                     g_mpeg.width);
                        c.gpr[2] = kOk;
                    });
    rt.register_hle("sceMpeg", 0x606A4649u,  // sceMpegDelete
                    [](Runtime &rt, AllegrexContext &c) {
                        if (c.gpr[4] != 0u) rt.memory().store32(c.gpr[4], 0u);
                        avc_stop();
                        audio_stop();
                        c.gpr[2] = kOk;
                    });

    // Ringbuffer
    rt.register_hle("sceMpeg", 0x37295ED8u,  // RingbufferConstruct
                    [](Runtime &rt, AllegrexContext &c) {
                        const std::uint32_t rb = c.gpr[4];
                        const std::uint32_t packets = c.gpr[5];
                        const std::uint32_t data = c.gpr[6];
                        const std::uint32_t callback = c.gpr[8];
                        const std::uint32_t param = c.gpr[9];
                        if (rb != 0u && rt.memory().contains(rb, 52u)) {
                            // Layout de SceMpegRingBuffer (PPSSPP sceMpeg.h).
                            rt.memory().zero(rb, 52u);
                            rt.memory().store32(rb + 0u, packets);
                            rt.memory().store32(rb + 16u, 2048u);
                            rt.memory().store32(rb + 20u, data);
                            rt.memory().store32(rb + 24u, callback);
                            rt.memory().store32(rb + 28u, param);
                            rt.memory().store32(rb + 32u, data + packets * 2048u);
                            rt.memory().store32(rb + 44u, c.gpr[28]);
                            g_mpeg_ring = rb;
                        }
                        g_mpeg_packets = packets;
                        g_mpeg_used = 0u;
                        c.gpr[2] = kOk;
                    });
    rt.register_hle("sceMpeg", 0x13407F13u,  // RingbufferDestruct
                    [](Runtime &, AllegrexContext &c) { c.gpr[2] = kOk; });
    rt.register_hle("sceMpeg", 0xB5F6DC87u,  // RingbufferAvailableSize
                    [](Runtime &rt, AllegrexContext &c) {
                        const std::uint32_t rb = c.gpr[4];
                        if (rb == 0u) { c.gpr[2] = 0u; return; }
                        const std::int32_t packets = std::int32_t(rt.memory().load32(rb));
                        const std::int32_t avail = std::int32_t(rt.memory().load32(rb + 12u));
                        c.gpr[2] = std::uint32_t(packets > avail ? packets - avail : 0);
                    });
    // RingbufferPut(rb, numPackets, available): como PPSSPP, los paquetes se
    // contabilizan en la estructura guest (read/writePos/avail). Los datos los
    // lee el decodificador host directamente del .pmf, por eso no se llama al
    // callback de lectura del juego.
    rt.register_hle("sceMpeg", 0xB240A59Eu,
                    [](Runtime &rt, AllegrexContext &c) {
                        const std::uint32_t rb = c.gpr[4];
                        if (rb == 0u) { c.gpr[2] = 0x80610002u; return; }
                        const std::int32_t packets = std::int32_t(rt.memory().load32(rb));
                        const std::int32_t avail = std::int32_t(rt.memory().load32(rb + 12u));
                        const std::int32_t libre = packets > avail ? packets - avail : 0;
                        const std::int32_t put = std::min<std::int32_t>(std::int32_t(c.gpr[5]), libre);
                        {
                            static unsigned n = 0;
                            if (n < 10u || n % 500u == 0u)
                                std::fprintf(stderr,
                                             "[mpeg] RingbufferPut #%u pedido=%u libre=%d put=%d\n",
                                             n, c.gpr[5], libre, put);
                            ++n;
                        }
                        if (put > 0) {
                            rt.memory().store32(rb + 4u, rt.memory().load32(rb + 4u) + put);
                            rt.memory().store32(rb + 8u, rt.memory().load32(rb + 8u) + put);
                            rt.memory().store32(rb + 12u, std::uint32_t(avail + put));
                        }
                        c.gpr[2] = std::uint32_t(put > 0 ? put : 0);
                    });

    // Streams y AU
    rt.register_hle("sceMpeg", 0x21FF80E4u,  // QueryStreamOffset
                    [](Runtime &rt, AllegrexContext &c) {
                        wr32(rt, c.gpr[6], 0x800u);
                        c.gpr[2] = kOk;
                    });
    rt.register_hle("sceMpeg", 0x611E9E11u,  // QueryStreamSize
                    [](Runtime &rt, AllegrexContext &c) {
                        std::uint32_t size = 0u;
                        if (c.gpr[4] != 0u && rt.memory().contains(c.gpr[4] + 12u, 4u)) {
                            size = rt.memory().load32(c.gpr[4] + 12u);
                        }
                        if (size == 0u || size > 0x08000000u) size = 0x00800000u;
                        wr32(rt, c.gpr[5], size);
                        c.gpr[2] = kOk;
                    });
    rt.register_hle("sceMpeg", 0x42560F23u,  // RegistStream
                    [](Runtime &, AllegrexContext &c) {
                        const std::uint32_t id = c.gpr[5] & 0xFu;
                        if (id == 0u) avc_start();  // stream 0 = AVC, 1 = ATRAC
                        if (!g_aud.started) audio_start();
                        if (mpeg_trace_enabled())
                            std::fprintf(stderr,
                                         "[mpeg-trace] RegistStream uid=%u num=%u video=%d audio=1\n",
                                         id, c.gpr[6], int(id == 0u));
                        c.gpr[2] = 0x09C0F000u + id * 0x40u;
                    });
    rt.register_hle("sceMpeg", 0x591A4AA2u,  // UnRegistStream
                    [](Runtime &, AllegrexContext &c) { c.gpr[2] = kOk; });
    rt.register_hle("sceMpeg", 0xA780CF7Eu,  // MallocAvcEsBuf
                    [](Runtime &, AllegrexContext &c) { c.gpr[2] = 0x09C20000u; });
    rt.register_hle("sceMpeg", 0xCEB870B1u,  // FreeAvcEsBuf
                    [](Runtime &, AllegrexContext &c) { c.gpr[2] = kOk; });
    rt.register_hle("sceMpeg", 0x167AFD9Eu,  // InitAu
                    [](Runtime &rt, AllegrexContext &c) {
                        if (c.gpr[6] != 0u && rt.memory().contains(c.gpr[6], 24u)) {
                            rt.memory().zero(c.gpr[6], 24u);
                            rt.memory().store32(c.gpr[6] + 16u, c.gpr[5]);
                            rt.memory().store32(c.gpr[6] + 20u, 0x800u);
                        }
                        c.gpr[2] = kOk;
                    });
    rt.register_hle("sceMpeg", 0xFE246728u,  // GetAvcAu
                    [](Runtime &rt, AllegrexContext &c) {
                        const bool real = avc_active();
                        {
                            static unsigned n = 0;
                            if (n < 10u || n % 100u == 0u)
                                std::fprintf(stderr,
                                             "[mpeg] GetAvcAu #%u real=%d au=%zu/%zu frame=%u\n",
                                             n, int(real), std::size_t(g_au_index),
                                             real ? std::size_t(g_avc.au_count()) : std::size_t(0),
                                             unsigned(g_mpeg.frame));
                            ++n;
                        }
                        if (real ? g_au_index >= g_avc.au_count()
                                 : g_mpeg.frame >= kMaxFrames) {
                            if (mpeg_trace_enabled())
                                std::fprintf(stderr,
                                             "[mpeg-trace] GetAvcAu EOS idx=%zu au=%zu real=%d\n",
                                             std::size_t(g_au_index),
                                             real ? std::size_t(g_avc.au_count()) : std::size_t(0),
                                             int(real));
                            c.gpr[2] = kMpegEndOfStream;
                            return;
                        }
                        if (g_mpeg_ring != 0u) {
                            // ~2,34 paquetes de 2 KB por AU (6313 paquetes / 2698 AU).
                            static double fraccion = 0.0;
                            fraccion += 2.34;
                            const auto n = std::uint32_t(fraccion);
                            fraccion -= n;
                            const std::uint32_t av = rt.memory().load32(g_mpeg_ring + 12u);
                            rt.memory().store32(g_mpeg_ring + 12u, av > n ? av - n : 0u);
                        }
                        if (c.gpr[6] != 0u && rt.memory().contains(c.gpr[6], 24u)) {
                            rt.memory().zero(c.gpr[6], 24u);
                            const std::uint64_t idx = real ? g_au_index : g_mpeg.frame;
                            std::int64_t pts = kVideoStartPts + std::int64_t(idx) * 3003;
                            std::int64_t dts = -1;
                            rt.memory().store32(c.gpr[6] + 0u, std::uint32_t(std::uint64_t(pts) >> 32));
                            rt.memory().store32(c.gpr[6] + 4u, std::uint32_t(std::uint64_t(pts)));
                            rt.memory().store32(c.gpr[6] + 8u, std::uint32_t(std::uint64_t(dts) >> 32));
                            rt.memory().store32(c.gpr[6] + 12u, std::uint32_t(std::uint64_t(dts)));
                            rt.memory().store32(c.gpr[6] + 16u, 0x09C20000u);
                            rt.memory().store32(c.gpr[6] + 20u, 0x800u);
                        }
                        if (real) ++g_au_index;
                        c.gpr[2] = kOk;
                    });
    rt.register_hle("sceMpeg", 0xE1CE83A7u,  // GetAtracAu
                    [](Runtime &rt, AllegrexContext &c) {
                        const bool real = g_aud.started && audio_ready();
                        if (real && g_aud.au_index >= g_aud.au_count) {
                            c.gpr[2] = kMpegEndOfStream;
                            return;
                        }
                        if (c.gpr[6] != 0u && rt.memory().contains(c.gpr[6], 24u)) {
                            rt.memory().zero(c.gpr[6], 24u);
                            // 90 kHz: 2048 muestras a 44,1 kHz = 4179,6 ticks.
                            const std::uint64_t idx = real ? g_aud.au_index : g_mpeg.frame;
                            const std::uint64_t pts = 90000ull + idx * 2048ull * 90000ull / 44100ull;
                            rt.memory().store32(c.gpr[6] + 0u, std::uint32_t(pts >> 32));
                            rt.memory().store32(c.gpr[6] + 4u, std::uint32_t(pts));
                            rt.memory().store32(c.gpr[6] + 8u, 0xFFFFFFFFu);
                            rt.memory().store32(c.gpr[6] + 12u, 0xFFFFFFFFu);
                            rt.memory().store32(c.gpr[6] + 16u, 0x09C30000u);
                            rt.memory().store32(c.gpr[6] + 20u, 752u);
                        }
                        if (real) ++g_aud.au_index;
                        {
                            static unsigned n = 0;
                            if (n < 5u || n % 120u == 0u)
                                std::fprintf(stderr,
                                             "[mpeg] AtracAu #%u idx=%llu pts=%llu\n", n,
                                             static_cast<unsigned long long>(
                                                 real ? g_aud.au_index : g_mpeg.frame),
                                             static_cast<unsigned long long>(
                                                 90000ull + std::uint64_t(real ? g_aud.au_index : g_mpeg.frame) *
                                                               2048ull * 90000ull / 44100ull));
                            ++n;
                        }
                        c.gpr[2] = kOk;
                    });

    // sceMpegAvcDecode(mpeg, au, frameWidth, bufferAddr, initAddr): bufferAddr
    // apunta a una variable que contiene el puntero al buffer de salida.
    rt.register_hle("sceMpeg", 0x0E3C2E9Du,  // AvcDecode
                    [](Runtime &rt, AllegrexContext &c) {
                        const std::uint32_t width = c.gpr[6];
                        const std::uint32_t buffer = rd32(rt, c.gpr[7]);
                        const std::uint32_t init_ptr = c.gpr[8];
                        const FrameSource src = deliver_frame(rt, buffer, width);
                        if (init_ptr != 0u) rt.memory().store32(init_ptr, 1u);
                        static unsigned n = 0;
                        if (mpeg_trace_enabled()) {
                            // Que se decodifico y en que buffer.
                            const std::uint32_t dec_w =
                                g_have_last_frame ? g_last_frame.width : 480u;
                            const std::uint32_t dec_h =
                                g_have_last_frame ? g_last_frame.height : kFrameHeight;
                            const std::uint64_t span =
                                std::uint64_t(width) * kFrameHeight * 4u;
                            std::fprintf(stderr,
                                         "[mpeg-trace] AvcDecode #%u frame=%u ret=0x%08X "
                                         "src=%s dec=%ux%u buf=0x%08X stride=%u span=0x%llX "
                                         "decoder=%d/%d t=%llums",
                                         n, unsigned(g_mpeg.frame), kOk,
                                         frame_source_name(src), dec_w, dec_h, buffer,
                                         width, static_cast<unsigned long long>(span),
                                         int(g_avc.active()), int(g_avc.finished()),
                                         static_cast<unsigned long long>(pes6_now_us() / 1000u));
                            trace_pixels("px", scan_pixels(rt, buffer, std::min(dec_w, width),
                                                           dec_h, width));
                            // Framebuffer que presenta el host y que hay en su VRAM.
                            trace_present_state(rt);
                            std::fputc('\n', stderr);
                        } else if (n < 10u || n % 100u == 0u) {
                            std::fprintf(stderr,
                                         "[mpeg] AvcDecode #%u frame=%u pts=%lld width=%u "
                                         "buffer=0x%08X t=%llums\n",
                                         n, unsigned(g_mpeg.frame),
                                         static_cast<long long>(kVideoStartPts +
                                                                std::int64_t(g_mpeg.frame) * 3003),
                                         width, buffer,
                                         static_cast<unsigned long long>(pes6_now_us() / 1000u));
                        }
                        ++n;
                        ++g_mpeg.frame;
                        c.gpr[2] = kOk;
                    });
    // sceMpegAvcDecodeStop(mpeg, frameWidth, bufferAddr, statusAddr)
    rt.register_hle("sceMpeg", 0x740FCCD1u,  // AvcDecodeStop
                    [](Runtime &rt, AllegrexContext &c) {
                        const std::uint32_t buffer = rd32(rt, c.gpr[6]);
                        if (g_have_last_frame) {
                            write_rgba_frame(rt, buffer, c.gpr[5], g_last_frame);
                        } else {
                            write_black_rgba(rt, buffer, c.gpr[5]);
                        }
                        wr32(rt, c.gpr[7], g_mpeg.frame);
                        if (mpeg_trace_enabled())
                            std::fprintf(stderr,
                                         "[mpeg-trace] AvcDecodeStop frames=%u buf=0x%08X last=%d\n",
                                         unsigned(g_mpeg.frame), buffer,
                                         int(g_have_last_frame));
                        c.gpr[2] = kOk;
                    });
    rt.register_hle("sceMpeg", 0x4571CC64u,  // AvcDecodeFlush
                    [](Runtime &, AllegrexContext &c) { c.gpr[2] = kOk; });
    // sceMpegAtracDecode(mpeg, au, bufferAddr, init): escribe 2048 muestras
    // s16 estereo (8192 B) en bufferAddr.
    rt.register_hle("sceMpeg", 0x800C44DFu,  // AtracDecode
                    [](Runtime &rt, AllegrexContext &c) {
                        const std::uint32_t buffer = c.gpr[6];
                        if (buffer != 0u && rt.memory().contains(buffer, kAtracOutBytes)) {
                            auto *dst = rt.memory().raw_pointer(buffer, kAtracOutBytes);
                            std::memset(dst, 0, kAtracOutBytes);
                            if (g_aud.started && audio_ready()) {
                                const std::size_t from =
                                    g_aud.decode_index * std::size_t(kAtracSamples) * 2u;
                                if (from < g_aud.pcm.size()) {
                                    const std::size_t n = std::min<std::size_t>(
                                        std::size_t(kAtracSamples) * 2u, g_aud.pcm.size() - from);
                                    std::memcpy(dst, g_aud.pcm.data() + from, n * 2u);
                                }
                            }
                        }
                        if (g_aud.started) ++g_aud.decode_index;
                        c.gpr[2] = kOk;
                    });
    rt.register_hle("sceMpeg", 0xF8DCB679u,  // QueryAtracEsSize
                    [](Runtime &rt, AllegrexContext &c) {
                        wr32(rt, c.gpr[5], 2112u);              // MPEG_ATRAC_ES_SIZE
                        wr32(rt, c.gpr[6], kAtracOutBytes);     // MPEG_ATRAC_ES_OUTPUT_SIZE
                        c.gpr[2] = kOk;
                    });
}

// ---- red: stubs definitivos ---------------------------------------------
//
// PES 6 PSP solo usa la red para el modo Wireless. El port no la implementa:
// todas las entradas devuelven un error negativo para que el juego desactive
// los menus online, salvo los getters que deben rellenar datos validos.

constexpr std::uint32_t kNetNotSupported = 0x80410B01u;

void install_network_stubs(Runtime &rt) {
    const auto fail = [](Runtime &, AllegrexContext &c) {
        c.gpr[2] = kNetNotSupported;
    };
    const auto ok = [](Runtime &, AllegrexContext &c) { c.gpr[2] = kOk; };

    // Getters que el juego puede consultar aunque la red este desactivada.
    rt.register_hle("sceNet", 0x0BF0A3AEu,  // sceNetGetLocalEtherAddr
                    [](Runtime &rt, AllegrexContext &c) {
                        const std::uint32_t dst = c.gpr[4];
                        if (dst != 0u && rt.memory().contains(dst, 6u)) {
                            const std::uint8_t mac[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x01};
                            for (std::uint32_t i = 0u; i < 6u; ++i) {
                                rt.memory().store8(dst + i, mac[i]);
                            }
                        }
                        c.gpr[2] = kOk;
                    });
    rt.register_hle("sceNet", 0x89360950u,  // sceNetEtherNtostr
                    [](Runtime &rt, AllegrexContext &c) {
                        const std::uint32_t src = c.gpr[4];
                        const std::uint32_t dst = c.gpr[5];
                        if (src != 0u && dst != 0u && rt.memory().contains(src, 6u)) {
                            char text[18];
                            std::snprintf(text, sizeof text, "%02X:%02X:%02X:%02X:%02X:%02X",
                                          rt.memory().load8(src + 0u),
                                          rt.memory().load8(src + 1u),
                                          rt.memory().load8(src + 2u),
                                          rt.memory().load8(src + 3u),
                                          rt.memory().load8(src + 4u),
                                          rt.memory().load8(src + 5u));
                            for (std::uint32_t i = 0u; i < sizeof text; ++i) {
                                rt.memory().store8(dst + i,
                                                   static_cast<std::uint8_t>(text[i]));
                            }
                        }
                        c.gpr[2] = kOk;
                    });
    rt.register_hle("sceNetAdhocctl", 0x75ECD386u,  // GetState
                    [](Runtime &rt, AllegrexContext &c) {
                        wr32(rt, c.gpr[4], 0u);
                        c.gpr[2] = kOk;
                    });
    rt.register_hle("sceWlanDrv", 0xD7763699u,  // GetSwitchState
                    [](Runtime &, AllegrexContext &c) { c.gpr[2] = 0u; });

    struct NetEntry { const char *library; std::uint32_t nid; bool ok; };
    static const NetEntry kEntries[] = {
        // sceNet
        {"sceNet", 0x39AF39A6u, false},  // sceNetInit
        {"sceNet", 0x281928A9u, true},   // sceNetTerm
        // sceNetAdhoc
        {"sceNetAdhoc", 0xE1D621D7u, false},  // Init
        {"sceNetAdhoc", 0xA62C6F57u, true},   // Term
        {"sceNetAdhoc", 0x6F92741Bu, false},  // PdpCreate
        {"sceNetAdhoc", 0x7F27BB5Eu, true},   // PdpDelete
        {"sceNetAdhoc", 0xABED3790u, false},  // PdpSend
        {"sceNetAdhoc", 0xDFE53E03u, false},  // PdpRecv
        // sceNetAdhocctl
        {"sceNetAdhocctl", 0xE26F226Eu, false},  // Init
        {"sceNetAdhocctl", 0x9D689E13u, true},   // Term
        {"sceNetAdhocctl", 0x0AD043EDu, false},  // Connect
        {"sceNetAdhocctl", 0x34401D65u, true},   // Disconnect
        {"sceNetAdhocctl", 0x20B317A0u, false},  // AddHandler
        {"sceNetAdhocctl", 0x6402490Bu, true},   // DelHandler
        // sceNetAdhocMatching
        {"sceNetAdhocMatching", 0x2A2A1E07u, false},  // Init
        {"sceNetAdhocMatching", 0x7945ECDAu, true},   // Term
        {"sceNetAdhocMatching", 0xCA5EDA6Fu, false},  // Create
        {"sceNetAdhocMatching", 0xF16EAF4Fu, true},   // Delete
        {"sceNetAdhocMatching", 0x93EF3843u, false},  // Start
        {"sceNetAdhocMatching", 0x32B156B3u, true},   // Stop
        {"sceNetAdhocMatching", 0x5E3D4B79u, false},  // SelectTarget
        {"sceNetAdhocMatching", 0xEA3C6108u, false},  // CancelTarget
        {"sceNetAdhocMatching", 0xB58E61B7u, false},  // SetHelloOpt
    };
    for (const auto &entry : kEntries) {
        rt.register_hle(entry.library, entry.nid, entry.ok ? ok : fail);
    }
}

// ---- resto de HLE de plataforma ------------------------------------------
//
// Modulos que el juego importa pero no forman parte del bucle de render:
// UMD, power, RTC, USB, suspend, interrupciones, stdio, io y LoadExec.

std::filesystem::path host_path(std::string path) {
    const std::string disc = "disc0:/PSP_GAME/USRDIR/";
    const std::string ms = "ms0:/";
    if (path.rfind(disc, 0) == 0) return std::filesystem::path("assets") / path.substr(disc.size());
    if (path.rfind("disc0:", 0) == 0) return std::filesystem::path("assets") / path.substr(6);
    if (path.rfind(ms, 0) == 0) return std::filesystem::path("assets") / "ms0" / path.substr(ms.size());
    if (path.rfind("umd0:", 0) == 0) return std::filesystem::path("assets") / path.substr(5);
    return std::filesystem::path("assets") / path;
}

void install_rest_hle(Runtime &rt) {
    // UMD: disco presente y listo; las esperas no bloquean.
    rt.register_hle("sceUmdUser", 0x46EBB729u,  // CheckMedium
                    [](Runtime &, AllegrexContext &c) { c.gpr[2] = 1u; });
    rt.register_hle("sceUmdUser", 0x6B4A146Cu,  // GetDriveStat
                    [](Runtime &, AllegrexContext &c) {
                        c.gpr[2] = 0x32u;  // PRESENT|INITED|READY
                    });
    for (std::uint32_t nid : {0x4A9E5E29u, 0x8EF08FCEu, 0x6AF9B50Au,
                              0xC6183D47u, 0xE83742BAu}) {
        rt.register_hle("sceUmdUser", nid,
                        [](Runtime &, AllegrexContext &c) { c.gpr[2] = kOk; });
    }
    rt.register_hle("sceUmdUser", 0xAEE7404Du,  // RegisterUMDCallBack
                    [](Runtime &, AllegrexContext &c) { c.gpr[2] = 0x5000u; });
    rt.register_hle("sceUmdUser", 0xBD2BDE07u,  // UnRegisterUMDCallBack
                    [](Runtime &, AllegrexContext &c) { c.gpr[2] = kOk; });

    // Energia, suspend y memoria volatil.
    rt.register_hle("scePower", 0x04B7766Eu,  // RegisterCallback
                    [](Runtime &, AllegrexContext &c) { c.gpr[2] = 0x5100u; });
    for (const char *library : {"scePower", "sceSuspendForUser"}) {
        rt.register_hle(library, 0x090CCB3Fu, [](Runtime &, AllegrexContext &c) { c.gpr[2] = kOk; });
        rt.register_hle(library, 0xEADB1BD7u, [](Runtime &, AllegrexContext &c) { c.gpr[2] = kOk; });
        rt.register_hle(library, 0x3AEE7261u, [](Runtime &, AllegrexContext &c) { c.gpr[2] = kOk; });
        rt.register_hle(library, 0x3E0271D3u, [](Runtime &, AllegrexContext &c) { c.gpr[2] = kOk; });
        rt.register_hle(library, 0xA569E425u, [](Runtime &, AllegrexContext &c) { c.gpr[2] = kOk; });
    }

    // RTC local.
    rt.register_hle("sceRtc", 0xE7C27D1Bu,  // GetCurrentClockLocalTime
                    [](Runtime &rt, AllegrexContext &c) {
                        const std::time_t now = std::time(nullptr);
                        std::tm tm{};
                        localtime_r(&now, &tm);
                        const std::uint32_t dst = c.gpr[4];
                        if (dst != 0u && rt.memory().contains(dst, 16u)) {
                            rt.memory().store16(dst + 0u, static_cast<std::uint16_t>(tm.tm_year + 1900));
                            rt.memory().store16(dst + 2u, static_cast<std::uint16_t>(tm.tm_mon + 1));
                            rt.memory().store16(dst + 4u, static_cast<std::uint16_t>(tm.tm_mday));
                            rt.memory().store16(dst + 6u, static_cast<std::uint16_t>(tm.tm_hour));
                            rt.memory().store16(dst + 8u, static_cast<std::uint16_t>(tm.tm_min));
                            rt.memory().store16(dst + 10u, static_cast<std::uint16_t>(tm.tm_sec));
                            rt.memory().store32(dst + 12u, 0u);
                        }
                        c.gpr[2] = kOk;
                    });

    // USB: no soportado; el juego desactiva la opcion.
    for (std::uint32_t nid : {0x586DB82Cu, 0xAE5DE6AFu, 0xC2464FA0u, 0xC572A9C8u}) {
        rt.register_hle("sceUsb", nid,
                        [](Runtime &, AllegrexContext &c) { c.gpr[2] = kNetNotSupported; });
    }

    // Interrupciones y stdio.
    // RegisterSubIntrHandler(intr, subintr, handler, arg): se guarda el de vblank.
    rt.register_hle("InterruptManager", 0xCA04A2B9u,
                    [](Runtime &, AllegrexContext &c) {
                        if (c.gpr[4] == 30u) {
                            g_vblank_handler = c.gpr[6];
                            g_vblank_arg = c.gpr[7];
                            g_vblank_gp = c.gpr[28];
                        }
                        c.gpr[2] = kOk;
                    });
    rt.register_hle("InterruptManager", 0xD61E6961u,
                    [](Runtime &, AllegrexContext &c) {
                        if (c.gpr[4] == 30u) g_vblank_handler = 0u;
                        c.gpr[2] = kOk;
                    });
    for (std::uint32_t nid : {0xFB8E22ECu}) {
        rt.register_hle("InterruptManager", nid,
                        [](Runtime &, AllegrexContext &c) { c.gpr[2] = kOk; });
    }
    rt.register_hle("StdioForUser", 0x172D316Eu, [](Runtime &, AllegrexContext &c) { c.gpr[2] = 0u; });
    rt.register_hle("StdioForUser", 0xA6BAB2E9u, [](Runtime &, AllegrexContext &c) { c.gpr[2] = 1u; });
    rt.register_hle("StdioForUser", 0xF78BA90Au, [](Runtime &, AllegrexContext &c) { c.gpr[2] = 2u; });

    // Io: chdir/ioctl/rename.
    rt.register_hle("IoFileMgrForUser", 0x55F4717Du,
                    [](Runtime &rt, AllegrexContext &c) {
                        (void)rt.memory().read_c_string(c.gpr[4], 512);
                        c.gpr[2] = kOk;
                    });
    rt.register_hle("IoFileMgrForUser", 0x63632449u,
                    [](Runtime &, AllegrexContext &c) { c.gpr[2] = kOk; });
    rt.register_hle("IoFileMgrForUser", 0x779103A0u,
                    [](Runtime &rt, AllegrexContext &c) {
                        const std::string from = rt.memory().read_c_string(c.gpr[4], 512);
                        const std::string to = rt.memory().read_c_string(c.gpr[5], 512);
                        std::error_code ec;
                        std::filesystem::rename(host_path(from), host_path(to), ec);
                        c.gpr[2] = ec ? static_cast<std::uint32_t>(-1) : kOk;
                    });

    // Libc: tiempo.
    rt.register_hle("UtilsForUser", 0x27CC57F0u,  // time
                    [](Runtime &rt, AllegrexContext &c) {
                        const std::time_t now = std::time(nullptr);
                        wr32(rt, c.gpr[4], static_cast<std::uint32_t>(now));
                        c.gpr[2] = static_cast<std::uint32_t>(now);
                    });
    rt.register_hle("UtilsForUser", 0x91E4F6A7u,  // clock
                    [](Runtime &, AllegrexContext &c) {
                        c.gpr[2] = static_cast<std::uint32_t>(std::clock());
                    });
    rt.register_hle("UtilsForUser", 0x71EC4271u,  // gettimeofday
                    [](Runtime &rt, AllegrexContext &c) {
                        const auto now = std::chrono::system_clock::now().time_since_epoch();
                        const auto us = std::chrono::duration_cast<std::chrono::microseconds>(now).count();
                        wr32(rt, c.gpr[4], static_cast<std::uint32_t>(us / 1000000));
                        wr32(rt, c.gpr[4] + 4u, static_cast<std::uint32_t>(us % 1000000));
                        c.gpr[2] = kOk;
                    });

    // LoadExec: salir del juego detiene el host.
    rt.register_hle("LoadExecForUser", 0x05572A5Fu,  // sceKernelExitGame
                    [](Runtime &rt, AllegrexContext &c) {
                        std::fprintf(stderr, "[hle] sceKernelExitGame\n");
                        rt.stop("sceKernelExitGame");
                        c.gpr[2] = kOk;
                    });
}

}  // namespace

void pes6_note_overlay_module(const char *name, std::uint32_t load_address,
                              std::uint32_t text_size, std::uint32_t data_size) {
    if (name == nullptr || load_address < 0x08800000u || load_address >= 0x0A000000u) {
        return;
    }
    // Varios overlays comparten ventana: solo hay uno cargado a la vez.
    for (auto it = g_overlay_modules.begin(); it != g_overlay_modules.end();) {
        if (it->second.base == load_address) {
            it = g_overlay_modules.erase(it);
        } else {
            ++it;
        }
    }
    std::uint64_t end = static_cast<std::uint64_t>(load_address) + 0x40u +
                        text_size + data_size;
    if (end > 0x0A000000u || end <= load_address) end = 0x0A000000u;
    const std::uint32_t uid = g_next_module_uid++;
    g_overlay_modules[uid] = {name, load_address, static_cast<std::uint32_t>(end)};
    std::fprintf(stderr, "[hle] modulo overlay '%s' uid=%u 0x%08X-0x%08X\n",
                 name, uid, load_address, static_cast<std::uint32_t>(end));
}

// Vblank asincrono (60 Hz) como en la PSP: el hilo del video (psmf) depende de
// que el handler registrado ponga el event flag aunque ningun hilo llame a
// sceDisplayWaitVblank. Solo dispara si no hubo un vblank en el ultimo frame.
std::uint64_t pes6_vblank_next_us() {
    return g_vblank_handler == 0u ? 0u : g_vblank_last_us + 16667u;
}

void pes6_vblank_tick(Runtime &rt) {
    if (g_vblank_handler == 0u) return;
    const std::uint64_t now = pes6_now_us();
    if (now - g_vblank_last_us < 16667u) return;
    AllegrexContext c{};
    c.gpr[28] = g_vblank_gp;
    c.gpr[29] = 0x09F00000u;
    pes6_fire_vblank_handler(rt, c);
}

void pes6_fire_vblank_handler(Runtime &rt, AllegrexContext &caller) {
    if (g_vblank_handler == 0u) return;
    static bool in_handler = false;
    if (in_handler) return;
    in_handler = true;
    g_vblank_last_us = pes6_now_us();
    // El handler corre con el estado del hilo interrumpido, no con registros a
    // cero: si es el motor de sonido/estado del PMF, lee sus globales y $sX y
    // con un contexto vacio toma otra rama (sonido mudo, sin SetFrameBuf).
    AllegrexContext cb = caller;
    cb.gpr[4] = 30u;
    cb.gpr[5] = g_vblank_arg;
    cb.gpr[28] = g_vblank_gp != 0u ? g_vblank_gp : caller.gpr[28];
    cb.gpr[29] = (caller.gpr[29] - 0x800u) & ~0xFu;
    cb.gpr[31] = 0u;
    static unsigned n = 0;
    if (n++ < 3 || std::getenv("PES6_VBLANK_LOG")) {
        std::fprintf(stderr, "[vblank-irq] #%u handler=0x%08X tabla0=0x%08X\n", n,
                     g_vblank_handler, rd32(rt, 0x089EA320u));
    }
    bool ok = rt.invoke_isolated_aot(g_vblank_handler, cb);
    // Un `j` final (tail call a un import) deja el destino en pc: se sigue la
    // cadena hasta volver al ra=0 del handler.
    for (int paso = 0; ok && paso < 8 && cb.pc != 0u && cb.pc != g_vblank_handler; ++paso) {
        static unsigned traza = 0;
        if (traza++ < 5)
            std::fprintf(stderr, "[vblank-irq] salto a 0x%08X\n", cb.pc);
        const std::uint32_t destino = cb.pc;
        ok = rt.invoke_isolated_aot(destino, cb);
    }
    if (!ok) {
        static unsigned fallos = 0;
        if (fallos++ < 3)
            std::fprintf(stderr, "[vblank-irq] handler 0x%08X sin AOT registrado\n", g_vblank_handler);
    }
    in_handler = false;
}

void pes6_install_extra_hle(Runtime &rt) {
    install_module_mgr(rt);
    install_utility(rt);
    install_mpeg(rt);
    install_network_stubs(rt);
    install_rest_hle(rt);
}

}  // namespace psprecomp

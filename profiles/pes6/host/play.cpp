// Host de juego Android: ventana SDL3 + presentacion Vulkan + scheduler.
//
// SDLActivity llama a esta funcion en su hilo nativo (SDLThread). El bucle
// alterna slices del scheduler cooperativo con el bombeo de eventos SDL, asi
// que el touch y el gamepad siguen vivos sin hilos adicionales. El estado de
// botones lo publica input.cpp para que lo lea el HLE de sceCtrl.
//
// La app solo arranca cuando GameActivity ha copiado/extraid las assets y llama
// a nativeStartGame(baseDir); hasta entonces se muestra el estado en Java.
#include <SDL3/SDL.h>

#include <jni.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <unistd.h>
#include <unwind.h>

#include <android/log.h>

#include <algorithm>
#include <array>
#include <sys/stat.h>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <exception>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <thread>
#include <vector>

#include "audio_device.hpp"
#include "hle_ram.hpp"
#include "ge/ge_present.hpp"
#include "input.hpp"
#include "psprecomp/allegrex_context.hpp"
#include "psprecomp/elf32.hpp"
#include "psprecomp/runtime.hpp"

namespace psprecomp {
using RuntimePreImportHook = void (*)(Runtime &, AllegrexContext &, std::string_view,
                                      std::uint32_t);
void set_runtime_pre_import_hook(RuntimePreImportHook hook) noexcept;
}  // namespace psprecomp

namespace psprecomp {
void register_generated_functions(Runtime &runtime);
void register_pes6_hle(Runtime &runtime);
void register_pes6_resume(Runtime &runtime);
void pes6_install_core_hle(Runtime &runtime);
void pes6_install_audio_hle(Runtime &runtime);
void pes6_install_ge(Runtime &runtime);
void pes6_hook_overlay_mount(Runtime &runtime, AllegrexContext &ctx,
                             std::uint32_t pc);
void pes6_register_leaf_returns(Runtime &runtime);
bool pes6_take_pending_thread(std::uint32_t *uid, std::uint32_t *entry,
                              std::uint32_t *arglen, std::uint32_t *argp);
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

namespace {

constexpr const char *kTag = "pes6play";
constexpr std::uint32_t kScreenWidth = 512;
constexpr std::uint32_t kScreenHeight = 272;

// Mismo mapa que main.cpp (hle_core.cpp).
constexpr std::uint32_t kMainSp = 0x09FFFFC0u;
constexpr std::uint32_t kK0 = 0x09FFF000u;
constexpr std::uint32_t kK1 = 0x09FFF400u;

std::mutex g_status_mu;
std::string g_status = "Iniciando...";
std::atomic<bool> g_game_requested{false};
std::atomic<bool> g_stop{false};
std::atomic<bool> g_paused{false};
std::string g_base_dir;

std::unique_ptr<pes6::ge::Presenter> g_presenter;
bool g_recreate_presenter = false;
std::uint32_t g_gamepad_mask = 0;
std::uint32_t g_gamepad_trigger_mask = 0;
SDL_Gamepad *g_gamepad = nullptr;
bool g_audio_open = false;

void set_status(const std::string &text) {
    {
        std::lock_guard<std::mutex> lock(g_status_mu);
        g_status = text;
    }
    __android_log_print(ANDROID_LOG_INFO, kTag, "%s", text.c_str());
    std::fprintf(stderr, "[play] %s\n", text.c_str());
}

std::string status_copy() {
    std::lock_guard<std::mutex> lock(g_status_mu);
    return g_status;
}

void present_frame(psprecomp::Runtime &runtime) {
    std::uint32_t address = 0, stride = 0, format = 0;
    pes6::ge::pes6_ge_get_framebuffer(address, stride, format);
    if (stride == 0 || !g_presenter) return;
    const std::uint32_t canon = address & 0x1FFFFFFFu;
    const std::uint8_t *base = nullptr;
    std::size_t size = 0, offset = 0;
    if (canon >= 0x08000000u && canon < 0x0A000000u) {
        const auto &ram = runtime.memory().bytes();
        base = ram.data();
        size = ram.size();
        offset = canon - 0x08000000u;
    } else if (canon >= 0x04000000u && canon < 0x04400000u) {
        const auto &vram = runtime.memory().vram_bytes();
        base = vram.data();
        size = vram.size();
        offset = canon - 0x04000000u;
    }
    if (base == nullptr) return;
    g_presenter->set_framebuffer(static_cast<std::uint32_t>(offset), stride, format);
    if (!g_presenter->present(base, size)) {
        // La superficie se pierde al pasar a segundo plano. Se recrea en la
        // siguiente vuelta; si falla repetidamente, el bucle no se bloquea.
        g_recreate_presenter = true;
    }
}

bool init_presenter(SDL_Window *window) {
    if (window == nullptr) return false;
    SDL_PropertiesID props = SDL_GetWindowProperties(window);
    void *native = SDL_GetPointerProperty(
        props, SDL_PROP_WINDOW_ANDROID_WINDOW_POINTER, nullptr);
    if (native == nullptr) {
        set_status("Vulkan: sin ANativeWindow");
        return false;
    }
    auto presenter = std::make_unique<pes6::ge::Presenter>();
    if (!presenter->init(kScreenWidth, kScreenHeight,
                         reinterpret_cast<std::uintptr_t>(native))) {
        set_status("Vulkan: " + presenter->error());
        return false;
    }
    g_presenter = std::move(presenter);
    return true;
}

std::uint32_t psp_bit_for_gamepad(std::uint8_t button) {
    switch (button) {
    case SDL_GAMEPAD_BUTTON_SOUTH: return 0x4000u;          // cruz
    case SDL_GAMEPAD_BUTTON_EAST: return 0x2000u;           // circulo
    case SDL_GAMEPAD_BUTTON_WEST: return 0x8000u;           // cuadrado
    case SDL_GAMEPAD_BUTTON_NORTH: return 0x1000u;          // triangulo
    case SDL_GAMEPAD_BUTTON_BACK: return 0x0001u;           // select
    case SDL_GAMEPAD_BUTTON_START: return 0x0008u;          // start
    case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: return 0x0100u;  // L
    case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: return 0x0200u; // R
    case SDL_GAMEPAD_BUTTON_DPAD_UP: return 0x0010u;
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: return 0x0020u;
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN: return 0x0040u;
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT: return 0x0080u;
    default: return 0u;
    }
}

// Stick SDL (-32768..32767) -> PSP (0..255, centro 128) con deadzone.
std::uint8_t axis_to_psp(Sint16 v) {
    constexpr Sint16 kDead = 8000;
    if (v > -kDead && v < kDead) return 128u;
    int out = 128 + static_cast<int>(v) * 127 / 32767;
    if (out < 0) out = 0;
    if (out > 255) out = 255;
    return static_cast<std::uint8_t>(out);
}

void apply_gamepad_state() {
    if (g_gamepad == nullptr) {
        pes6_set_gamepad_axes(128u, 128u);
        return;
    }
    pes6_set_gamepad_axes(
        axis_to_psp(SDL_GetGamepadAxis(g_gamepad, SDL_GAMEPAD_AXIS_LEFTX)),
        axis_to_psp(SDL_GetGamepadAxis(g_gamepad, SDL_GAMEPAD_AXIS_LEFTY)));
    const bool l2 =
        SDL_GetGamepadAxis(g_gamepad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) > 16000;
    const bool r2 =
        SDL_GetGamepadAxis(g_gamepad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) > 16000;
    g_gamepad_trigger_mask = (l2 ? 0x0100u : 0u) | (r2 ? 0x0200u : 0u);
    pes6_set_gamepad_buttons(g_gamepad_mask | g_gamepad_trigger_mask);
}

void close_gamepad() {
    if (g_gamepad != nullptr) SDL_CloseGamepad(g_gamepad);
    g_gamepad = nullptr;
    g_gamepad_mask = 0;
    g_gamepad_trigger_mask = 0;
    pes6_set_gamepad_buttons(0u);
    pes6_set_gamepad_axes(128u, 128u);
}

void open_gamepad(SDL_JoystickID id) {
    if (g_gamepad != nullptr) SDL_CloseGamepad(g_gamepad);
    g_gamepad = SDL_OpenGamepad(id);
    if (g_gamepad == nullptr) {
        std::fprintf(stderr, "[pad] no se pudo abrir el mando: %s\n", SDL_GetError());
        return;
    }
    std::fprintf(stderr, "[pad] mando abierto: %s\n",
                 SDL_GetGamepadName(g_gamepad));
    apply_gamepad_state();
}

void pump_events(SDL_Window *window) {
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
        switch (event.type) {
        case SDL_EVENT_QUIT:
        case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
            g_stop.store(true);
            break;
        case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
        case SDL_EVENT_WINDOW_RESTORED:
            if (g_presenter) g_recreate_presenter = true;
            break;
        case SDL_EVENT_WINDOW_FOCUS_LOST:
            g_paused.store(true);
            break;
        case SDL_EVENT_WINDOW_FOCUS_GAINED:
            g_paused.store(false);
            break;
        case SDL_EVENT_GAMEPAD_ADDED:
            open_gamepad(event.gdevice.which);
            break;
        case SDL_EVENT_GAMEPAD_REMOVED:
            if (g_gamepad != nullptr &&
                SDL_GetGamepadID(g_gamepad) == event.gdevice.which) {
                close_gamepad();
            }
            break;
        case SDL_EVENT_GAMEPAD_AXIS_MOTION:
            apply_gamepad_state();
            break;
        case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        case SDL_EVENT_GAMEPAD_BUTTON_UP: {
            const std::uint32_t bit = psp_bit_for_gamepad(event.gbutton.button);
            if (bit != 0u) {
                if (event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN)
                    g_gamepad_mask |= bit;
                else
                    g_gamepad_mask &= ~bit;
                pes6_set_gamepad_buttons(g_gamepad_mask | g_gamepad_trigger_mask);
            }
            break;
        }
        default:
            break;
        }
    }
    if (g_recreate_presenter) {
        g_recreate_presenter = false;
        g_presenter.reset();
        init_presenter(window);
    }
}

// ---- Traza de llamadas HLE (anillo de las ultimas) y detector de bloqueos ------
namespace {
struct TrazaHle {
    std::uint64_t t_us;
    std::int32_t hilo;
    char lib[20];
    std::uint32_t nid, a0, a1, a2, a3, ra;
};
constexpr std::size_t kTrazaHle = 256;
TrazaHle g_traza[kTrazaHle];
std::uint64_t g_traza_n = 0;
struct CuentaHle { char lib[20]; std::uint64_t n; };
std::map<std::uint32_t, CuentaHle> g_cuentas_hle;  // por NID

void traza_hle_hook(psprecomp::Runtime &, psprecomp::AllegrexContext &c, std::string_view lib,
                    std::uint32_t nid) {
    TrazaHle &e = g_traza[g_traza_n++ % kTrazaHle];
    e.t_us = psprecomp::pes6_now_us();
    e.hilo = psprecomp::runtime_thread_uid();
    std::snprintf(e.lib, sizeof e.lib, "%.*s", static_cast<int>(lib.size()), lib.data());
    e.nid = nid;
    e.a0 = c.gpr[4];
    e.a1 = c.gpr[5];
    e.a2 = c.gpr[6];
    e.a3 = c.gpr[7];
    e.ra = c.gpr[31];
    CuentaHle &cuenta = g_cuentas_hle[nid];
    if (cuenta.n++ == 0) std::memcpy(cuenta.lib, e.lib, sizeof cuenta.lib);
    // Arranque completo en el log (comparable con la traza de PPSSPP).
    if (g_traza_n <= 600u) {
        std::fprintf(stderr, "[hle-ini] #%llu t=%llums hilo=%d %s::%08X a0=%08X a1=%08X a2=%08X ra=%08X\n",
                     static_cast<unsigned long long>(g_traza_n),
                     static_cast<unsigned long long>(e.t_us / 1000u), e.hilo, e.lib, nid, e.a0,
                     e.a1, e.a2, e.ra);
    }
}

// Cuantas veces se llamo a cada import (cobertura de HLE en el juego real).
void volcar_cuentas_hle() {
    for (const auto &kv : g_cuentas_hle) {
        std::fprintf(stderr, "[hle-cuentas] %s::%08X x%llu\n", kv.second.lib, kv.first,
                     static_cast<unsigned long long>(kv.second.n));
    }
}

// Vuelca las ultimas `n` llamadas (las mas antiguas primero). Los nombres de los
// NID se resuelven fuera con tools/leer_log.py y psp_nids_ppsspp.csv.
void volcar_traza_hle(const char *motivo, std::size_t n) {
    std::fprintf(stderr, "[hle-traza] ---- %s (ultimas %zu de %llu llamadas) ----\n", motivo,
                 std::min<std::uint64_t>(n, std::min<std::uint64_t>(g_traza_n, kTrazaHle)),
                 static_cast<unsigned long long>(g_traza_n));
    const std::uint64_t total = std::min<std::uint64_t>(g_traza_n, kTrazaHle);
    const std::uint64_t cuantas = std::min<std::uint64_t>(n, total);
    for (std::uint64_t i = g_traza_n - cuantas; i < g_traza_n; ++i) {
        const TrazaHle &e = g_traza[i % kTrazaHle];
        std::fprintf(stderr,
                     "[hle-traza] t=%llums hilo=%d %s::%08X a0=%08X a1=%08X a2=%08X a3=%08X ra=%08X\n",
                     static_cast<unsigned long long>(e.t_us / 1000u), e.hilo, e.lib, e.nid, e.a0,
                     e.a1, e.a2, e.a3, e.ra);
    }
}
}  // namespace

struct HostThread {
    std::uint32_t uid{};
    std::uint32_t entry{};
    psprecomp::AllegrexContext ctx{};
    bool ready{false};
    std::uint64_t corridas{0};  // veces que el scheduler le dio turno
    std::uint64_t ultimo{0};    // numero de slice global de su ultimo turno
    bool dead{false};
    bool blocked{false};
    bool is_delay{false};
    std::uint32_t sema{};
    std::uint64_t wake_us{};
    std::uint32_t pila_base{0};
    std::uint32_t pila_tam{0};
    bool pila_libre{false};
};

struct Game {
    std::unique_ptr<psprecomp::Runtime> runtime;
    std::vector<HostThread> threads;
    std::size_t next = 0;
    std::uint32_t gp = 0;
    bool done = false;
    // Anti-inanicion: slices seguidos del mismo hilo y contador global.
    std::uint64_t slice_n{0};
    std::uint32_t racha_uid{0};
    std::uint32_t racha{0};
};

std::unique_ptr<Game> g_game;
int g_miss_count = 0;

// Contador de despachos por unidad AOT (8 KiB): dice que unidades merecen
// -O2 en el APK sin adivinar. Coste: un incremento por despacho.
constexpr std::uint32_t kAotBase = 0x08804000u;
constexpr std::uint32_t kAotUnitBytes = 8192u;
constexpr std::size_t kAotUnitsMax = 0x1408000u / kAotUnitBytes;  // imagen del ELF
std::uint32_t g_hot[kAotUnitsMax];

void volcar_hot() {
    std::array<std::pair<std::uint32_t, std::uint32_t>, 8> top{};
    std::uint64_t total = 0;
    for (std::uint32_t i = 0; i < kAotUnitsMax; ++i) {
        const std::uint32_t n = g_hot[i];
        if (n == 0u) continue;
        total += n;
        for (std::size_t k = 0; k < top.size(); ++k) {
            if (n > top[k].second) {
                for (std::size_t j = top.size() - 1; j > k; --j) top[j] = top[j - 1];
                top[k] = {i, n};
                break;
            }
        }
    }
    if (total == 0u) return;
    std::fprintf(stderr, "[hot] total=%llu", static_cast<unsigned long long>(total));
    for (const auto &p : top) {
        if (p.second == 0u) continue;
        std::fprintf(stderr, " u%04u=0x%08X:%u", p.first,
                     kAotBase + p.first * kAotUnitBytes, p.second);
    }
    std::fputc('\n', stderr);
}

void pre_dispatch(psprecomp::Runtime &runtime, psprecomp::AllegrexContext &ctx,
                  std::uint32_t pc, std::int32_t) {
    if (pc >= kAotBase) {
        const std::uint32_t u = (pc - kAotBase) / kAotUnitBytes;
        if (u < kAotUnitsMax) ++g_hot[u];
    }
    psprecomp::pes6_hook_overlay_mount(runtime, ctx, pc);
}

bool miss_hook(psprecomp::Runtime &, psprecomp::AllegrexContext &ctx,
               std::uint32_t pc) {
    if (pc == 0u) {
        // Retorno a ra=0: fin normal de un hilo (p. ej. el de arranque uid 1).
        // No es un error ni debe tapar el estado "Ejecutando".
        std::fprintf(stderr, "[miss] pc=0 ra=0x%08X (fin de hilo)\n", ctx.gpr[31]);
        return false;
    }
    // Todos los pc distintos al log (tools/misses_desde_log.py los resume).
    if (g_miss_count < 256) {
        std::fprintf(stderr,
                     "[miss] pc=0x%08X ra=0x%08X sp=0x%08X (no recompilado)\n",
                     pc, ctx.gpr[31], ctx.gpr[29]);
    }
    if (g_miss_count < 8) {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "PC sin recompilar: 0x%08X", pc);
        set_status(buf);
    }
    ++g_miss_count;
    return false;  // sin reanudacion: se para con un error visible
}

void add_thread(Game &game, std::uint32_t uid, std::uint32_t pc, std::uint32_t sp,
                std::uint32_t a0, std::uint32_t a1) {
    HostThread thread;
    thread.uid = uid;
    thread.entry = pc;
    thread.ready = true;
    thread.ctx.pc = pc;
    thread.ctx.gpr[28] = game.gp;
    thread.ctx.gpr[29] = sp;
    thread.ctx.gpr[4] = a0;
    thread.ctx.gpr[5] = a1;
    thread.ctx.gpr[26] = kK0;
    thread.ctx.gpr[27] = kK1;
    game.threads.push_back(thread);
}

#if !PES6_ANDROID_HAS_GAME
// El APK shell no ejecuta el juego, pero enlaza igualmente todo el host. Las
// variables volatile conservan la reubicacion de cada instalador, asi que el
// enlazador detecta en CI cualquier fuente olvidada en CMake antes de compilar
// el APK jugable.
using InstallFn = void (*)(psprecomp::Runtime &);
using HookFn = void (*)(psprecomp::Runtime &, psprecomp::AllegrexContext &,
                        std::uint32_t);
[[maybe_unused]] volatile InstallFn g_link_core = &psprecomp::pes6_install_core_hle;
[[maybe_unused]] volatile InstallFn g_link_audio = &psprecomp::pes6_install_audio_hle;
[[maybe_unused]] volatile InstallFn g_link_ge = &psprecomp::pes6_install_ge;
[[maybe_unused]] volatile InstallFn g_link_leaves = &psprecomp::pes6_register_leaf_returns;
[[maybe_unused]] volatile InstallFn g_link_input = &psprecomp::pes6_install_input;
[[maybe_unused]] volatile InstallFn g_link_generated = &psprecomp::register_generated_functions;
[[maybe_unused]] volatile InstallFn g_link_hle = &psprecomp::register_pes6_hle;
[[maybe_unused]] volatile InstallFn g_link_resume = &psprecomp::register_pes6_resume;
[[maybe_unused]] volatile HookFn g_link_overlay = &psprecomp::pes6_hook_overlay_mount;
#endif

void start_game() {
    std::string base_dir;
    {
        std::lock_guard<std::mutex> lock(g_status_mu);
        base_dir = g_base_dir;
    }
    if (!base_dir.empty()) {
        if (chdir(base_dir.c_str()) != 0) {
            set_status("No se pudo entrar en " + base_dir);
            return;
        }
    }
#if !PES6_ANDROID_HAS_GAME
    set_status(
        "Este APK no incluye el motor del juego (build sin corpus AOT).");
    return;
#else
    try {
        auto game = std::make_unique<Game>();
        game->runtime = std::make_unique<psprecomp::Runtime>();
        psprecomp::set_runtime_pre_import_hook(traza_hle_hook);
        auto elf = psprecomp::Elf32Image::from_file("assets/pes6_EBOOT.ELF");
        const auto relocs = elf.load_and_relocate(game->runtime->memory());
        const auto module = elf.find_module_info(game->runtime->memory());
        std::size_t imports = 0;
        if (module) {
            imports = elf.scan_imports(game->runtime->memory(), *module).size();
        }
        game->gp = module ? module->gp : 0u;

        psprecomp::register_generated_functions(*game->runtime);
        psprecomp::register_pes6_hle(*game->runtime);
        psprecomp::register_pes6_resume(*game->runtime);
        psprecomp::pes6_install_core_hle(*game->runtime);
        psprecomp::pes6_install_audio_hle(*game->runtime);
        psprecomp::pes6_install_ge(*game->runtime);
        psprecomp::pes6_register_leaf_returns(*game->runtime);
        psprecomp::pes6_install_input(*game->runtime);

        psprecomp::set_runtime_pre_dispatch_hook(pre_dispatch);
        // El gestor de overlays puede llamarse desde cadenas nativas que no pasan
        // por el pre-despacho: sin este enganche el modulo no se monta y su AOT
        // no se resuelve ("No recompiled function registered at 0x08D18E68").
        psprecomp::set_runtime_pre_chained_call_hook(
            [](psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx,
               std::uint32_t target, std::uint32_t) {
                psprecomp::pes6_hook_overlay_mount(rt, ctx, target);
            });
        psprecomp::set_runtime_miss_hook(miss_hook);

        g_miss_count = 0;
        add_thread(*game, 1u, elf.runtime_entry(), kMainSp, 0u, 0u);
        psprecomp::pes6_ram_volcar(*game->runtime, "arranque");
        g_audio_open = psprecomp::pes6_audio_open_device();
        g_game = std::move(game);
        char message[160];
        std::snprintf(message, sizeof(message),
                      "Ejecutando (entry 0x%08X, %zu funciones, %zu imports, %u relocs, audio %s)",
                      elf.runtime_entry(), g_game->runtime->function_count(), imports,
                      relocs.total, g_audio_open ? "AAudio" : "silencio");
        set_status(message);
    } catch (const std::exception &e) {
        if (g_audio_open) {
            psprecomp::pes6_audio_close_device();
            g_audio_open = false;
        }
        g_game.reset();
        set_status(std::string("Error al arrancar: ") + e.what());
    }
#endif
}

void stop_game() {
    if (g_audio_open) {
        psprecomp::pes6_audio_close_device();
        g_audio_open = false;
    }
    g_game.reset();
}

// ---- Avisos de rendimiento (ADPF) y espera activa -------------------------
// En Android, sin toques en pantalla el gobernador baja la frecuencia de la
// CPU y el juego pierde fps (34-56/s inestables en los logs). Se abre una
// sesion APerformanceHint (Android 13+, via dlsym: la APK soporta Android 8)
// con el hilo del juego y se informa el tiempo de reloj de cada cuadro contra
// un presupuesto de 1/60 s. Respaldo: si no hay sesion, la espera entre
// cuadros es activa (el gobernador ve el nucleo ocupado). PES6_HINT=0 apaga
// los avisos; PES6_SPIN=0/1 prohibe/fuerza la espera activa.
struct HintApi {
    void *(*get_manager)() = nullptr;
    void *(*create)(void *, const int32_t *, size_t, int64_t) = nullptr;
    int (*report)(void *, int64_t) = nullptr;
    void *session = nullptr;
    bool tried = false;
};
HintApi g_hint;

void hint_open() {
    if (g_hint.tried) return;
    g_hint.tried = true;
    const char *e = std::getenv("PES6_HINT");
    if (e != nullptr && e[0] == '0') {
        std::fprintf(stderr, "[hint] desactivado (PES6_HINT=0)\n");
        return;
    }
    void *lib = dlopen("libandroid.so", RTLD_NOW);
    if (lib == nullptr) return;
    g_hint.get_manager = reinterpret_cast<void *(*)()>(dlsym(lib, "APerformanceHint_getManager"));
    g_hint.create = reinterpret_cast<void *(*)(void *, const int32_t *, size_t, int64_t)>(
        dlsym(lib, "APerformanceHint_createSession"));
    g_hint.report = reinterpret_cast<int (*)(void *, int64_t)>(
        dlsym(lib, "APerformanceHint_reportActualWorkDuration"));
    if (g_hint.get_manager == nullptr || g_hint.create == nullptr || g_hint.report == nullptr) {
        std::fprintf(stderr, "[hint] sin APerformanceHint (Android < 13)\n");
        return;
    }
    void *manager = g_hint.get_manager();
    const int32_t tid = static_cast<int32_t>(gettid());
    if (manager != nullptr) g_hint.session = g_hint.create(manager, &tid, 1, 16666667);
    std::fprintf(stderr, "[hint] sesion de rendimiento %s (tid=%d)\n",
                 g_hint.session != nullptr ? "activa" : "no disponible", tid);
}

void hint_frame(std::uint64_t frame_us) {
    if (g_hint.session != nullptr)
        g_hint.report(g_hint.session, static_cast<int64_t>(frame_us) * 1000);
}

bool spin_wait_enabled() {
    static const int forced = [] {
        const char *e = std::getenv("PES6_SPIN");
        return e != nullptr ? (e[0] == '0' ? 0 : 1) : -1;
    }();
    if (forced >= 0) return forced == 1;
    return g_hint.session == nullptr;
}

void run_slice(Game &game, std::uint64_t max_dispatches) {
    auto &runtime = *game.runtime;
    auto &threads = game.threads;

    // Contador de frames independiente del perfilado: mide el ritmo real de
    // presentacion (escena/menu/partido) aunque ge_perf no emita.
    if (psprecomp::pes6_take_frame_pending()) {
        present_frame(runtime);
        static std::uint64_t fps_marca = 0, fps_cuenta = 0;
        ++fps_cuenta;
        const std::uint64_t ahora = psprecomp::pes6_now_us();
        hint_open();
        static std::uint64_t ultimo_cuadro_us = 0;
        if (ultimo_cuadro_us != 0) hint_frame(ahora - ultimo_cuadro_us);
        ultimo_cuadro_us = ahora;
        if (fps_marca == 0) fps_marca = ahora;
        if (ahora - fps_marca >= 1000000u) {
            std::fprintf(stderr, "[fps] %llu/s\n",
                         static_cast<unsigned long long>(fps_cuenta));
            fps_cuenta = 0;
            fps_marca = ahora;
        }
    }

    // Reap de hilos muertos (mismo criterio que main.cpp). La pila se suelta
    // en cuanto el hilo muere, no al reapear: si no, 4 hilos muertos dejaban
    // medio megabyte retenido y los psmf del video no cabian.
    for (auto &t : threads) {
        if (t.dead && !t.pila_libre) {
            psprecomp::pes6_ram_pila_liberar(t.uid);
            t.pila_libre = true;
        }
    }
    if (std::count_if(threads.begin(), threads.end(),
                      [](const HostThread &t) { return t.dead; }) > 4) {
        threads.erase(std::remove_if(threads.begin(), threads.end(),
                                     [](const HostThread &t) { return t.dead; }),
                      threads.end());
        game.next = 0;
    }
    std::uint32_t te = 0, tl = 0, tp = 0, tuid = 0;
    auto alive = static_cast<std::size_t>(std::count_if(
        threads.begin(), threads.end(), [](const HostThread &t) { return !t.dead; }));
    // Sin tope fijo de 8 (dejaba fuera a los psmf del video); el limite real es
    // la zona de pilas. Se mira la pila pedida antes de sacar el hilo de la
    // cola: si no cabe, se queda pendiente para cuando se libere una.
    std::uint32_t pedida = 0;
    const char *nombre = "?";
    while (alive < 24 &&
           psprecomp::pes6_pending_thread_pila(&pedida, &nombre) &&
           psprecomp::pes6_ram_pila_cabe(pedida) != 0u &&
           psprecomp::pes6_take_pending_thread(&tuid, &te, &tl, &tp)) {
        std::uint32_t base_pila = 0, tam_pila = 0;
        if (!psprecomp::pes6_ram_pila_asignar(tuid, nombre, pedida, &base_pila,
                                              &tam_pila)) {
            std::fprintf(stderr,
                         "[ram] sin pila para '%s' uid=%u (%u B): hilo no arranca\n",
                         nombre, tuid, pedida);
            continue;
        }
        const std::uint32_t sp = base_pila + tam_pila - 16u;
        std::uint32_t alen = 0;
        const std::uint8_t *abytes = psprecomp::pes6_last_thread_args(&alen);
        std::uint32_t sp_ini = sp, a1 = tp;
        if (alen != 0u) {
            // Copia de argp en la pila del hilo (semantica de StartThread).
            sp_ini = sp - ((alen + 15u) & ~15u) - 16u;
            for (std::uint32_t i = 0; i < alen; ++i)
                runtime.memory().store8(sp_ini + 16u + i, abytes[i]);
            a1 = sp_ini + 16u;
        }
        add_thread(game, tuid, te, sp_ini, tl, a1);
        threads.back().pila_base = base_pila;
        threads.back().pila_tam = tam_pila;
        ++alive;
    }
    if (alive == 0) {
        // Solo se termina cuando no queda ningun hilo vivo. El hilo de arranque
        // (uid 1) muere en pc=0 al ceder el control al juego; eso no es el final.
        set_status("Juego terminado: no quedan hilos");
        game.done = true;
        return;
    }

    {
        // Diagnostico para el log (stderr -> Descargas): maquina de estados de
        // escenas del juego (0x0888D298, estado en 0x08A0C9A0, tabla en
        // 0x089A168C) y las tres listas de tareas que esperan los estados 2/4
        // (cabezas en 0x089F5E08/10/18, ver 0x08829C58). Una linea por segundo
        // mas una por cada cambio de estado, con el PC de cada hilo.
        static std::uint64_t last_diag_us = 0;
        static std::uint32_t last_state = 0xFFFFFFFFu;
        const std::uint64_t t_us = psprecomp::pes6_now_us();
        // Pila de escenas real del juego: pares (estado, contador de frames) en
        // 0x089ECF88 (0 boot, 1 bootcheck, 2 intro, 3 titulo, 4 menu, 5 carga,
        // 8 partido, 14 entrenamiento). El byte 0x08A0C9A0 que se leia antes
        // no es esa pila y salia siempre 0.
        const std::uint32_t state = runtime.memory().load32(0x089ECF88u);
        // Detector de bloqueos: si el estado de escena no cambia en 10 s se vuelca
        // el anillo de llamadas HLE (otra vez cada 30 s mientras siga igual).
        static std::uint64_t estado_desde_us = 0, ultimo_volcado_us = 0;
        if (state != last_state) {
            estado_desde_us = t_us;
            ultimo_volcado_us = 0;
        } else if (t_us - estado_desde_us >= 10000000u &&
                   (ultimo_volcado_us == 0 || t_us - ultimo_volcado_us >= 30000000u)) {
            ultimo_volcado_us = t_us;
            volcar_traza_hle("estado de escena sin cambios", 120);
            volcar_cuentas_hle();
            psprecomp::pes6_ram_volcar(runtime, "bloqueo");
            volcar_hot();
            for (const auto &t : threads) {
                if (t.dead || !t.blocked) continue;
                std::fprintf(stderr, "[seq]   espera uid=%u pc=%08X %s sema=%u\n", t.uid, t.ctx.pc,
                             t.is_delay ? "delay" : "semaforo/otro", t.sema);
            }
        }
        // Mapa de RAM cada N segundos si PES6_RAM=N (0 o sin variable: solo
        // arranque y bloqueo). Sirve para comparar con docs/MEMORIA.md.
        static std::uint64_t ultimo_ram_us = 0;
        static const std::uint64_t ram_cada_us = [] {
            // En el APK no se pueden poner variables: por defecto, un volcado
            // por minuto (PES6_RAM=0 lo apaga).
            const char *v = std::getenv("PES6_RAM");
            const auto s = v != nullptr ? std::strtoull(v, nullptr, 0) : 60ull;
            return static_cast<std::uint64_t>(s) * 1000000ull;
        }();
        if (ram_cada_us != 0u && t_us - ultimo_ram_us >= ram_cada_us) {
            ultimo_ram_us = t_us;
            psprecomp::pes6_ram_volcar(runtime, "periodico");
            volcar_hot();
        }
        if (state != last_state || t_us - last_diag_us >= 1000000u) {
            last_state = state;
            last_diag_us = t_us;
            std::fprintf(stderr,
                         "[seq] t=%llums escena=%u sub=%u fr=%u/%u listas=%08X,%08X,%08X "
                         "sceneflags=%02X/%08X\n",
                         static_cast<unsigned long long>(t_us / 1000u), state,
                         runtime.memory().load32(0x089ECF90u),
                         runtime.memory().load32(0x089ECF8Cu),
                         runtime.memory().load32(0x089ECF94u),
                         runtime.memory().load32(0x089F5E08u),
                         runtime.memory().load32(0x089F5E10u),
                         runtime.memory().load32(0x089F5E18u),
                         runtime.memory().load8(0x08A0C998u),
                         runtime.memory().load32(0x08A0C99Cu));
            // Diagnostico de la cola de carga "kt" (hilos 0x0882CE90/60/14): estado
            // de las colas, de las peticiones enlazadas y de cada hilo (3 volcados).
            static int kt_volcados = 0;
            if (kt_volcados < 3 && t_us >= 6000000u) {
                ++kt_volcados;
                auto &m = runtime.memory();
                std::fprintf(stderr, "[kt] --- volcado %d: tabla 0x089F5E00..0x089F5E80\n", kt_volcados);
                for (std::uint32_t a = 0x089F5E00u; a < 0x089F5E80u; a += 16u) {
                    std::fprintf(stderr, "[kt] %08X: %08X %08X %08X %08X\n", a, m.load32(a),
                                 m.load32(a + 4u), m.load32(a + 8u), m.load32(a + 12u));
                }
                for (std::uint32_t q = 1u; q <= 3u; ++q) {
                    std::uint32_t req = m.load32(0x089F5E00u + q * 8u);
                    for (int n = 0; n < 3 && req != 0u && req < 0x0A000000u; ++n) {
                        std::fprintf(stderr, "[kt] cola%u req%d @%08X:", q, n, req);
                        for (std::uint32_t o = 0; o < 0x90u; o += 4u) {
                            if (o % 32u == 0u) std::fprintf(stderr, "\n[kt]   +%02X:", o);
                            std::fprintf(stderr, " %08X", m.load32(req + o));
                        }
                        std::fprintf(stderr, "\n");
                        req = m.load32(req);  // siguiente (+0)
                    }
                }
                for (const auto &t : threads) {
                    if (t.dead) continue;
                    std::fprintf(stderr,
                                 "[kt] hilo uid=%u pc=%08X ra=%08X sp=%08X a0=%08X v0=%08X s0=%08X %s sema=%u\n",
                                 t.uid, t.ctx.pc, t.ctx.gpr[31], t.ctx.gpr[29], t.ctx.gpr[4],
                                 t.ctx.gpr[2], t.ctx.gpr[16], t.blocked ? "bloq" : "listo", t.sema);
                }
            }
            for (const auto &t : threads) {
                if (t.dead) continue;
                std::fprintf(stderr, "[seq]   hilo uid=%u pc=%08X %s%s clave=%u listo=%d corridas=%llu\n",
                             t.uid, t.ctx.pc, t.blocked ? "bloqueado" : "listo",
                             t.blocked && t.is_delay ? "(delay)" : "",
                             psprecomp::pes6_thread_prio(t.uid), t.ready ? 1 : 0,
                             static_cast<unsigned long long>(t.corridas));
            }
        }
    }

    psprecomp::pes6_vblank_tick(runtime);
    std::uint32_t woken = 0;
    while (psprecomp::pes6_take_woken(&woken)) {
        for (auto &thread : threads) {
            if (thread.uid == woken) thread.blocked = false;
        }
    }
    for (auto &thread : threads) {
        if (!thread.dead && psprecomp::pes6_thread_deleted(thread.uid)) thread.dead = true;
    }
    const std::uint64_t now = psprecomp::pes6_now_us();
    for (auto &thread : threads) {
        if (thread.blocked && thread.is_delay && now >= thread.wake_us)
            thread.blocked = false;
    }

    int chosen = -1;
    std::uint32_t best_prio = UINT32_MAX;
    for (std::size_t i = 0; i < threads.size(); ++i) {
        const std::size_t index = (game.next + i) % threads.size();
        if (threads[index].ready && !threads[index].dead && !threads[index].blocked) {
            const std::uint32_t pr = psprecomp::pes6_thread_prio(threads[index].uid);
            if (chosen < 0 || pr < best_prio) {
                chosen = static_cast<int>(index);
                best_prio = pr;
            }
        }
    }
    // Anti-inanicion. El orden es por prioridad real, como en la PSP, pero el
    // HLE no bloquea todavia en todos los sitios donde el hardware si lo hace:
    // en el video, `user_main` (prio 32) sondea sceMpegRingbufferAvailableSize
    // sin ceder, y los tres hilos `psmf` (prio 61-64), que son quienes llenan el
    // anillo y copian los frames, no llegaban a correr nunca (corridas=0 en el
    // emulador): pantalla negra con el audio parado. Si un hilo monopoliza mas
    // de kRachaMax slices seguidos, se da un slice al listo que lleva mas
    // tiempo sin correr.
    ++game.slice_n;
    if (chosen >= 0) {
        constexpr std::uint32_t kRachaMax = 200;
        const std::uint32_t cuid = threads[static_cast<std::size_t>(chosen)].uid;
        if (cuid == game.racha_uid) {
            ++game.racha;
        } else {
            game.racha_uid = cuid;
            game.racha = 1;
        }
        if (game.racha > kRachaMax) {
            int hambre = -1;
            for (std::size_t i = 0; i < threads.size(); ++i) {
                const auto &t = threads[i];
                if (!t.ready || t.dead || t.blocked || t.uid == cuid) continue;
                if (game.slice_n - t.ultimo <= kRachaMax) continue;
                if (hambre < 0 || t.ultimo < threads[static_cast<std::size_t>(hambre)].ultimo)
                    hambre = static_cast<int>(i);
            }
            if (hambre >= 0) {
                static unsigned n = 0;
                if (n++ < 20u)
                    std::fprintf(stderr,
                                 "[sched] anti-inanicion: turno a uid=%u (uid=%u lleva %u slices seguidos)\n",
                                 threads[static_cast<std::size_t>(hambre)].uid, cuid, game.racha);
                chosen = hambre;
                game.racha = 0;
                game.racha_uid = 0;
            }
        }
    }
    if (chosen < 0) {
        std::uint64_t next_wake = UINT64_MAX;
        for (const auto &thread : threads) {
            if (thread.blocked && thread.is_delay && thread.wake_us < next_wake)
                next_wake = thread.wake_us;
        }
        std::uint64_t alarm_due = UINT64_MAX;
        if (psprecomp::pes6_alarms_idle(runtime, &alarm_due) && alarm_due < next_wake)
            next_wake = alarm_due;
        if (next_wake != UINT64_MAX) {
            const std::uint64_t current = psprecomp::pes6_now_us();
            if (next_wake > current) {
                const auto wait_us = (next_wake - current) /
                                     psprecomp::pes6_time_scale();
                const auto limit = std::min<std::uint64_t>(wait_us, 16000u);
                if (spin_wait_enabled()) {
                    const auto t0 = std::chrono::steady_clock::now();
                    while (std::chrono::duration_cast<std::chrono::microseconds>(
                               std::chrono::steady_clock::now() - t0).count() <
                           static_cast<long long>(limit)) {
                    }
                } else {
                    std::this_thread::sleep_for(std::chrono::microseconds(limit));
                }
            }
        } else {
            set_status("Scheduler: sin hilos listos");
            game.done = true;
        }
        return;
    }
    game.next = static_cast<std::size_t>(chosen) + 1;
    auto &thread = threads[static_cast<std::size_t>(chosen)];
    ++thread.corridas;
    thread.ultimo = game.slice_n;

    static const std::uint64_t slice = [] {
        const char *env = std::getenv("PES6_SLICE_DISPATCH");
        const auto value = env != nullptr ? std::strtoull(env, nullptr, 0) : 0ull;
        return value != 0ull ? value : 8000ull;
    }();
    const std::uint64_t chunk = std::min(slice, max_dispatches);

    runtime.context() = thread.ctx;
    psprecomp::set_runtime_thread_identity(static_cast<std::int32_t>(thread.uid),
                                           "android");
    try {
        runtime.run(thread.ctx.pc, chunk);
    } catch (const std::exception &e) {
        // Un acceso fuera de RAM u otro error del guest llegaba sin capturar al
        // hilo de SDL_main y abortaba la app (std::terminate) sin dejar estado.
        // Ahora se registra completo en el log y se muestra la primera linea.
        thread.ctx = runtime.context();
        std::fprintf(stderr, "[play] excepcion en hilo uid=%u: %s\n", thread.uid, e.what());
        std::string first = e.what();
        first = first.substr(0, first.find('\n'));
        set_status("Excepcion: " + first);
        game.done = true;
        return;
    }
    thread.ctx = runtime.context();

    std::uint32_t buid = 0, bsema = 0;
    bool bdelay = false;
    std::uint64_t bwake = 0;
    if (psprecomp::pes6_take_block(&buid, &bsema, &bdelay, &bwake)) {
        thread.blocked = true;
        thread.is_delay = bdelay;
        thread.sema = bsema;
        thread.wake_us = bdelay ? bwake : 0;
    } else if (thread.ctx.pc == 0) {
        thread.dead = true;
        psprecomp::pes6_thread_ended(thread.uid);
        if (thread.uid == 4096u) {
            // user_main es el hilo principal del juego: si muere, se acaba.
            set_status("user_main termino");
            game.done = true;
        } else if (thread.uid == 1u) {
            // El hilo de arranque termina en pc=0 cuando el juego ya tiene sus
            // propios hilos. Antes se cerraba aqui el juego entero; ahora solo
            // se marca muerto y el scheduler sigue con el resto.
            std::fprintf(stderr,
                         "[sched] hilo de arranque (uid 1) termino; el juego continua\n");
        }
    } else if (runtime.stop_reason() != "yield" &&
               runtime.stop_reason().rfind("Dispatch limit", 0) != 0) {
        {
            const auto &c = thread.ctx;
            std::fprintf(stderr,
                         "[parada] hilo=%u pc=%08X ra=%08X sp=%08X a0=%08X a1=%08X a2=%08X a3=%08X "
                         "v0=%08X s0=%08X\n",
                         thread.uid, c.pc, c.gpr[31], c.gpr[29], c.gpr[4], c.gpr[5], c.gpr[6],
                         c.gpr[7], c.gpr[2], c.gpr[16]);
        }
        set_status("Parada: " + runtime.stop_reason());
        game.done = true;
    }
}

}  // namespace

// ---- Captura de cierres nativos -> <base_dir>/pes6_app.log --------------------
namespace {
char g_crash_path[512];
struct BtState { int fd; int n; };
_Unwind_Reason_Code crash_frame(struct _Unwind_Context *ctx, void *arg) {
    auto *st = static_cast<BtState *>(arg);
    const std::uintptr_t pc = _Unwind_GetIP(ctx);
    if (pc == 0 || st->n >= 40) return _URC_END_OF_STACK;
    Dl_info info;
    char line[320];
    int len;
    if (dladdr(reinterpret_cast<void *>(pc), &info) && info.dli_fname) {
        const char *base = std::strrchr(info.dli_fname, '/');
        len = std::snprintf(line, sizeof line, "[crash]   #%d pc=%p %s+0x%lx %s\n", st->n,
                            reinterpret_cast<void *>(pc), base ? base + 1 : info.dli_fname,
                            static_cast<unsigned long>(pc - reinterpret_cast<std::uintptr_t>(info.dli_fbase)),
                            info.dli_sname ? info.dli_sname : "");
    } else {
        len = std::snprintf(line, sizeof line, "[crash]   #%d pc=%p\n", st->n,
                            reinterpret_cast<void *>(pc));
    }
    if (len > 0) (void)!write(st->fd, line, static_cast<size_t>(len));
    ++st->n;
    return _URC_NO_REASON;
}
void crash_handler(int sig, siginfo_t *info, void *) {
    const int fd = open(g_crash_path, O_WRONLY | O_APPEND | O_CREAT, 0644);
    if (fd >= 0) {
        char line[200];
        const int len = std::snprintf(line, sizeof line,
                                      "[crash] senal %d codigo %d direccion %p hilo %d\n", sig,
                                      info ? info->si_code : 0, info ? info->si_addr : nullptr,
                                      static_cast<int>(gettid()));
        if (len > 0) (void)!write(fd, line, static_cast<size_t>(len));
        BtState st{fd, 0};
        _Unwind_Backtrace(crash_frame, &st);
        close(fd);
    }
    signal(sig, SIG_DFL);
    raise(sig);
}
// sigaltstack es por hilo: sin esto un desbordamiento de pila no llega a escribir el [crash].
void install_thread_altstack() {
    static thread_local bool done = false;
    if (done) return;
    done = true;
    stack_t ss{};
    ss.ss_size = 64 * 1024;
    ss.ss_sp = std::malloc(ss.ss_size);
    if (ss.ss_sp != nullptr) sigaltstack(&ss, nullptr);
}
void install_crash_handler(const std::string &base_dir) {
    static bool done = false;
    if (done) return;
    done = true;
    ::mkdir((base_dir + "/logs").c_str(), 0777);
    std::snprintf(g_crash_path, sizeof g_crash_path, "%s/logs/pes6_app.log", base_dir.c_str());
    install_thread_altstack();
    struct sigaction sa{};
    sa.sa_sigaction = crash_handler;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_RESETHAND;
    sigemptyset(&sa.sa_mask);
    for (int sig : {SIGSEGV, SIGBUS, SIGABRT, SIGILL, SIGFPE}) sigaction(sig, &sa, nullptr);
}
}  // namespace

extern "C" JNIEXPORT void JNICALL
Java_com_yotakon_pes6recomp_GameActivity_nativeStartGame(JNIEnv *env, jobject,
                                                         jstring base_dir) {
    if (base_dir == nullptr) return;
    const char *text = env->GetStringUTFChars(base_dir, nullptr);
    if (text == nullptr) return;
    {
        std::lock_guard<std::mutex> lock(g_status_mu);
        g_base_dir = text;
    }
    env->ReleaseStringUTFChars(base_dir, text);
    install_crash_handler(g_base_dir);
    {
        // stderr (trazas del HLE y del host) va a un fichero que la app copia
        // a Descargas/PES6Recomp_log.txt para poder enviarlo facilmente.
        static bool log_open = false;
        if (!log_open) {
            ::mkdir((g_base_dir + "/logs").c_str(), 0777);
            const std::string path = g_base_dir + "/logs/pes6.log";
            if (std::freopen(path.c_str(), "w", stderr) != nullptr) {
                std::setvbuf(stderr, nullptr, _IOLBF, 0);
                log_open = true;
            }
        }
    }
    // Variables de diagnostico sin recompilar: <base>/env.txt con lineas
    // NOMBRE=VALOR (# comenta). En el APK no hay otra forma de poner
    // PES6_MPEG_TRACE, PES6_GE_LOG, etc.
    if (FILE *f = std::fopen((g_base_dir + "/env.txt").c_str(), "r")) {
        char line[256];
        while (std::fgets(line, sizeof line, f) != nullptr) {
            std::string s(line);
            while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' '))
                s.pop_back();
            const auto eq = s.find('=');
            if (s.empty() || s[0] == '#' || eq == std::string::npos || eq == 0) continue;
            const std::string k = s.substr(0, eq), v = s.substr(eq + 1);
            setenv(k.c_str(), v.c_str(), 1);
            std::fprintf(stderr, "[env] %s=%s\n", k.c_str(), v.c_str());
        }
        std::fclose(f);
    }
    g_game_requested.store(true);
}

extern "C" JNIEXPORT void JNICALL
Java_com_yotakon_pes6recomp_GameActivity_nativeSetButtons(JNIEnv *, jobject,
                                                          jint mask) {
    pes6_set_buttons(static_cast<std::uint32_t>(mask));
}

extern "C" JNIEXPORT void JNICALL
Java_com_yotakon_pes6recomp_GameActivity_nativeStop(JNIEnv *, jobject) {
    g_stop.store(true);
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_yotakon_pes6recomp_GameActivity_nativeHasGame(JNIEnv *, jobject) {
    return PES6_ANDROID_HAS_GAME ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_yotakon_pes6recomp_GameActivity_nativeStatus(JNIEnv *env, jobject) {
    return env->NewStringUTF(status_copy().c_str());
}

static int run_main() {
    psprecomp::GuestMemory::tolerate_invalid = true;
    install_thread_altstack();
    SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");
    SDL_SetHint(SDL_HINT_ANDROID_TRAP_BACK_BUTTON, "0");
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS | SDL_INIT_GAMEPAD)) {
        set_status(std::string("SDL_Init: ") + SDL_GetError());
        return 1;
    }
    {
        int ng = 0;
        SDL_JoystickID *ids = SDL_GetGamepads(&ng);
        for (int i = 0; i < ng && g_gamepad == nullptr; ++i) open_gamepad(ids[i]);
        if (ids != nullptr) SDL_free(ids);
    }
    SDL_Window *window = SDL_CreateWindow(
        "PES6 Recomp", static_cast<int>(kScreenWidth),
        static_cast<int>(kScreenHeight), SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE);
    if (window == nullptr) {
        set_status(std::string("SDL_CreateWindow: ") + SDL_GetError());
        SDL_Quit();
        return 1;
    }

    // Perfilado a logcat para el banco de pruebas del emulador (1 linea/s).
    setenv("PES6_PERF", "1", 0);
    init_presenter(window);
    set_status("Esperando datos del juego");

    // Entrada guionizada para pruebas en emulador: <base>/pad_script.txt con
    // lineas "ms mascara_hex" (mascara PSP vigente desde ese instante).
    std::vector<std::pair<std::uint64_t, std::uint32_t>> pad_script;
    std::uint64_t pad_t0 = 0;
    std::size_t pad_idx = 0;

    while (!g_stop.load()) {
        pump_events(window);
        if (g_game_requested.exchange(false)) {
            if (g_game) {
                stop_game();
                g_gamepad_mask = 0;
                pes6_set_gamepad_buttons(0);
                pes6_set_buttons(0);
            }
            start_game();
            pad_script.clear();
            pad_idx = 0;
            pad_t0 = SDL_GetTicks();
            if (FILE *f = std::fopen((g_base_dir + "/pad_script.txt").c_str(), "r")) {
                unsigned long long ms = 0;
                unsigned mask = 0;
                while (std::fscanf(f, "%llu %x", &ms, &mask) == 2)
                    pad_script.emplace_back(ms, mask);
                std::fclose(f);
                std::fprintf(stderr, "[pad] guion con %zu pasos\n", pad_script.size());
            }
        }
        while (pad_idx < pad_script.size() &&
               SDL_GetTicks() - pad_t0 >= pad_script[pad_idx].first) {
            pes6_set_gamepad_buttons(pad_script[pad_idx].second);
            std::fprintf(stderr, "[pad] t=%llums mascara=%04X\n",
                         static_cast<unsigned long long>(SDL_GetTicks() - pad_t0),
                         pad_script[pad_idx].second);
            ++pad_idx;
        }
        if (g_game) {
            if (g_game->done) {
                stop_game();
                continue;
            }
            if (!g_paused.load()) {
                run_slice(*g_game, 8000u);
            } else {
                SDL_Delay(16);
            }
        } else {
            SDL_Delay(16);
        }
    }

    stop_game();
    g_presenter.reset();
    pes6_set_buttons(0);
    pes6_set_gamepad_buttons(0);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}

// El hilo de SDL_main de Android tiene ~1 MiB de pila y el codigo AOT (-O0) encadena
// llamadas entre unidades (hasta 48 niveles, marcos grandes): se desbordaba al arrancar
// (SIGSEGV en recomp_unit_0037/0038). Todo el host corre en un hilo con pila grande.
static void *main_thread_entry(void *arg) {
    *static_cast<int *>(arg) = run_main();
    return nullptr;
}

extern "C" int SDL_main(int, char **) {
    int result = 1;
    pthread_t thread;
    for (std::size_t mb : {512u, 256u, 64u, 16u}) {
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setstacksize(&attr, mb * 1024u * 1024u);
        const int rc = pthread_create(&thread, &attr, main_thread_entry, &result);
        pthread_attr_destroy(&attr);
        if (rc == 0) {
            pthread_join(thread, nullptr);
            return result;
        }
    }
    return run_main();
}

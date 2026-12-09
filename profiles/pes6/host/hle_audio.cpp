// HLE de audio del perfil PES 6 (PSP ULES00476).
//
// Cubre los 9 NID de sceAudio, los 21 de sceSasCore y los 10 de
// sceAtrac3plus que importa el EBOOT. sceAudio y sceSasCore generan PCM real
// (44.100 Hz, s16); sceAtrac3plus mantiene el estado de streaming y devuelve
// silencio hasta que se integre un decoder ATRAC3+.
//
// Diseno:
//   * Un unico sink de host recibe el buffer final de sceAudio. Sin sink,
//     PES6_AUDIO_DUMP=<fichero> vuelca PCM crudo (s16le, 44100, estereo) con un
//     limite de segundos para no llenar el almacenamiento.
//   * SasCore mezcla 32 voces VAG (PS-ADPCM) o ruido. La envolvente ADSR y el
//     resampling siguen el comportamiento de la hardware/PPSSPP (pitch 12.12,
//     interpolacion lineal, alturas de envolvente de 30 bits).
//   * sceAudio aplica el volumen del canal (0x8000 = unidad) y entrega el
//     bloque al sink de forma sincrona. El sink no bloquea al host (pararia
//     todos los hilos del guest); el ritmo lo marca la variante *Blocking con
//     una espera cooperativa del hilo llamante.
//   * El estado es global al proceso porque el runtime actual ejecuta los
//     hilos del guest de forma cooperativa en un solo hilo de host.
#include "hle_audio.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <vector>

#include "atrac_decoder.hpp"
#include "psprecomp/runtime.hpp"

namespace psprecomp {

// hle_core.cpp: bloquea al hilo actual del guest hasta `us` microsegundos.
void pes6_delay_us(Runtime &rt, std::uint64_t us);
// hle_core.cpp: reloj emulado (el mismo que usan delays y vblank).
std::uint64_t pes6_now_us();

namespace {

constexpr std::uint32_t kSampleRate = 44100u;
constexpr std::size_t kMaxChannels = 8u;
constexpr std::size_t kMaxSasVoices = 32u;
constexpr std::uint32_t kSasGrainDefault = 0x100u;
constexpr int kSasPitchBase = 0x1000;
constexpr int kSasPitchMax = 0x4000;
constexpr int kSasVolumeMax = 0x1000;
constexpr std::int64_t kSasEnvelopeMax = 0x40000000;

// sceAudio
constexpr std::uint32_t kAudioErrNotInit = 0x80260001u;
constexpr std::uint32_t kAudioErrInvalidChannel = 0x80260003u;
constexpr std::uint32_t kAudioErrNoChannels = 0x80260005u;
constexpr std::uint32_t kAudioErrSize = 0x80260006u;
constexpr std::uint32_t kAudioErrInvalidFormat = 0x80260007u;
constexpr std::uint32_t kAudioErrNotReserved = 0x80260008u;
constexpr std::uint32_t kAudioErrInvalidVolume = 0x8026000Bu;
// Mismo codigo que PPSSPP/hardware: el canal ya tiene un buffer sonando.
constexpr std::uint32_t kAudioErrBusy = 0x80260004u;

// sceSasCore
constexpr std::uint32_t kSasErrBadAddress = 0x80420005u;
constexpr std::uint32_t kSasErrInvalidGrain = 0x80420001u;
constexpr std::uint32_t kSasErrInvalidMaxVoices = 0x80420002u;
constexpr std::uint32_t kSasErrInvalidOutputMode = 0x80420003u;
constexpr std::uint32_t kSasErrInvalidSampleRate = 0x80420004u;
constexpr std::uint32_t kSasErrInvalidVoice = 0x80420010u;
constexpr std::uint32_t kSasErrInvalidNoise = 0x80420011u;
constexpr std::uint32_t kSasErrInvalidPitch = 0x80420012u;
constexpr std::uint32_t kSasErrInvalidCurve = 0x80420013u;
constexpr std::uint32_t kSasErrInvalidParameter = 0x80420014u;
constexpr std::uint32_t kSasErrInvalidLoop = 0x80420015u;
constexpr std::uint32_t kSasErrVoicePaused = 0x80420016u;
constexpr std::uint32_t kSasErrInvalidVolume = 0x80420018u;
constexpr std::uint32_t kSasErrInvalidAdsrRate = 0x80420019u;
constexpr std::uint32_t kSasErrRevInvalidType = 0x80420020u;
constexpr std::uint32_t kSasErrRevInvalidFeedback = 0x80420021u;
constexpr std::uint32_t kSasErrRevInvalidDelay = 0x80420022u;
constexpr std::uint32_t kSasErrRevInvalidVolume = 0x80420023u;
constexpr std::uint32_t kSasErrNotInit = 0x80420100u;

// sceAtrac3plus
constexpr std::uint32_t kAtracErrNoId = 0x80630003u;
constexpr std::uint32_t kAtracErrAllDataLoaded = 0x80630009u;
constexpr std::uint32_t kAtracErrSizeTooSmall = 0x80630011u;
constexpr std::uint32_t kAtracErrNoLoopInformation = 0x80630021u;
constexpr std::uint32_t kAtracErrSecondBufferNotNeeded = 0x80630022u;
constexpr std::uint32_t kAtracErrAddDataTooBig = 0x80630018u;
// Valor que devuelve el hardware en GetRemainFrame cuando la pista entera esta
// en memoria (PPSSPP: PSP_ATRAC_ALLDATA_IS_ON_MEMORY).
constexpr std::uint32_t kAtracAllDataOnMemory = 0xFFFFFFFFu;

int &log_budget_ref() {
    static int budget = -2;
    if (budget == -2) {
        const char *env = std::getenv("PES6_AUDIO_LOG");
        budget = env ? std::atoi(env) : 0;
    }
    return budget;
}

void audio_log(const char *fmt, ...) {
    int &budget = log_budget_ref();
    if (budget <= 0) return;
    --budget;
    va_list args;
    va_start(args, fmt);
    std::fputs("[audio] ", stderr);
    std::vfprintf(stderr, fmt, args);
    std::fputc('\n', stderr);
    va_end(args);
}

void set_ret(AllegrexContext &ctx, std::uint32_t value) { ctx.gpr[2] = value; }

// ---------------------------------------------------------------- sink host

Pes6AudioSink g_sink = nullptr;
void *g_sink_user = nullptr;
std::FILE *g_dump = nullptr;
bool g_dump_checked = false;
std::uint64_t g_dump_frames = 0;
std::uint64_t g_dump_limit = 0;
std::uint64_t g_dump_peak = 0;    // pico absoluto del PCM volcado
std::uint64_t g_dump_energy = 0;  // suma de cuadrados (para el RMS)
std::uint64_t g_frames_emitted = 0;
std::vector<std::int16_t> g_emit_buffer;

void close_dump() {
    if (g_dump == nullptr) return;
    std::fflush(g_dump);
    std::fclose(g_dump);
    g_dump = nullptr;
    const std::uint64_t samples = g_dump_frames * 2u;
    const double rms = samples != 0u
                           ? std::sqrt(static_cast<double>(g_dump_energy) /
                                       static_cast<double>(samples))
                           : 0.0;
    std::fprintf(stderr,
                 "[audio] dump: %llu frames (%.2f s), pico=%llu, rms=%.1f en %s\n",
                 static_cast<unsigned long long>(g_dump_frames),
                 static_cast<double>(g_dump_frames) / kSampleRate,
                 static_cast<unsigned long long>(g_dump_peak), rms,
                 std::getenv("PES6_AUDIO_DUMP") ? std::getenv("PES6_AUDIO_DUMP") : "?");
}

void ensure_dump() {
    if (g_dump_checked) return;
    g_dump_checked = true;
    const char *path = std::getenv("PES6_AUDIO_DUMP");
    if (path == nullptr || *path == '\0') return;
    g_dump = std::fopen(path, "wb");
    if (g_dump == nullptr) {
        std::fprintf(stderr, "[audio] no se pudo abrir PES6_AUDIO_DUMP=%s\n", path);
        return;
    }
    std::uint64_t seconds = 60;
    if (const char *env = std::getenv("PES6_AUDIO_DUMP_SECONDS")) {
        seconds = std::strtoull(env, nullptr, 0);
        if (seconds == 0) seconds = 60;
    }
    g_dump_limit = seconds * kSampleRate;
    std::atexit(close_dump);
    std::fprintf(stderr, "[audio] dump PCM s16le %u Hz estereo -> %s (limite %llu s)\n",
                 kSampleRate, path, static_cast<unsigned long long>(seconds));
}

void emit_frames(const std::int16_t *interleaved, std::size_t frames) {
    g_frames_emitted += frames;
    if (g_sink != nullptr) {
        g_sink(interleaved, frames, kSampleRate, g_sink_user);
        return;
    }
    ensure_dump();
    if (g_dump == nullptr || g_dump_frames >= g_dump_limit) return;
    const std::size_t left = static_cast<std::size_t>(g_dump_limit - g_dump_frames);
    const std::size_t n = std::min(frames, left);
    std::fwrite(interleaved, sizeof(std::int16_t) * 2u, n, g_dump);
    g_dump_frames += n;
    for (std::size_t i = 0; i < n * 2u; ++i) {
        const std::int64_t value = interleaved[i];
        const std::uint64_t magnitude =
            static_cast<std::uint64_t>(value < 0 ? -value : value);
        if (magnitude > g_dump_peak) g_dump_peak = magnitude;
        g_dump_energy += static_cast<std::uint64_t>(value * value);
    }
}

void emit_guest_audio(Runtime &rt, std::uint32_t address, std::size_t frames,
                      bool mono, int left_volume, int right_volume) {
    if (frames == 0u) return;
    if (g_sink == nullptr) {
        ensure_dump();
        if (g_dump == nullptr) return;
    }
    const std::size_t samples_per_frame = mono ? 1u : 2u;
    const auto *src = reinterpret_cast<const std::int16_t *>(
        rt.memory().raw_pointer(address, frames * samples_per_frame * sizeof(std::int16_t)));
    if (src == nullptr) return;

    g_emit_buffer.resize(frames * 2u);
    const bool unity = left_volume == 0x8000 && right_volume == 0x8000;
    // PPSSPP/hardware: volumen de canal con `(s64)sample * vol >> 15` (0x8000 =
    // unidad, redondeo hacia -infinito), no una division que trunca hacia cero.
    const auto scale = [](int sample, int volume) -> int {
        return static_cast<int>((static_cast<std::int64_t>(sample) * volume) >> 15);
    };
    if (mono) {
        for (std::size_t i = 0; i < frames; ++i) {
            const int s = src[i];
            const int l = unity ? s : scale(s, left_volume);
            const int r = unity ? s : scale(s, right_volume);
            g_emit_buffer[i * 2u] = static_cast<std::int16_t>(std::clamp(l, -32768, 32767));
            g_emit_buffer[i * 2u + 1u] = static_cast<std::int16_t>(std::clamp(r, -32768, 32767));
        }
    } else if (unity) {
        std::memcpy(g_emit_buffer.data(), src, frames * 2u * sizeof(std::int16_t));
    } else {
        for (std::size_t i = 0; i < frames; ++i) {
            const int l = scale(src[i * 2u], left_volume);
            const int r = scale(src[i * 2u + 1u], right_volume);
            g_emit_buffer[i * 2u] = static_cast<std::int16_t>(std::clamp(l, -32768, 32767));
            g_emit_buffer[i * 2u + 1u] = static_cast<std::int16_t>(std::clamp(r, -32768, 32767));
        }
    }
    emit_frames(g_emit_buffer.data(), frames);
}

// -------------------------------------------------------------- sceAudio

struct AudioChannel {
    bool reserved = false;
    std::uint32_t sample_count = 0;
    std::uint32_t format = 0;  // 0 = estereo, 1 = mono
    int left_volume = 0x8000;
    int right_volume = 0x8000;
    // Reproduccion tipo DMA (como PPSSPP): un solo buffer por canal. Mientras
    // `end_us` este en el futuro el canal esta ocupado; `sceAudioOutput`
    // devuelve CHANNEL_BUSY y las variantes *Blocking esperan a que termine.
    std::uint64_t end_us = 0;
};

std::array<AudioChannel, kMaxChannels> g_channels{};

std::uint32_t channel_remaining_frames(const AudioChannel &ch, std::uint64_t now) {
    if (ch.end_us <= now) return 0u;
    const std::uint64_t us = ch.end_us - now;
    // Redondeo hacia arriba: cualquier resto audible cuenta como frame.
    return static_cast<std::uint32_t>((us * kSampleRate + 999999u) / 1000000u);
}

bool channel_busy(const AudioChannel &ch, std::uint64_t now) {
    return ch.end_us > now;
}

// Marca el buffer como sonando durante su duracion real (44.1 kHz).
void channel_start(AudioChannel &ch, std::uint32_t frames, std::uint64_t now) {
    ch.end_us = now + static_cast<std::uint64_t>(frames) * 1000000ull / kSampleRate;
}

AudioChannel *channel_at(std::uint32_t index) {
    return index < kMaxChannels ? &g_channels[index] : nullptr;
}

std::uint32_t audio_ch_reserve(Runtime &, AllegrexContext &ctx) {
    std::int32_t requested = static_cast<std::int32_t>(ctx.gpr[4]);
    const std::uint32_t sample_count = ctx.gpr[5];
    const std::uint32_t format = ctx.gpr[6];
    if (requested < 0) {
        // PPSSPP/hardware: busca de 7 hacia abajo y solo cuenta un canal como
        // libre cuando no esta reservado y ya ha terminado de sonar.
        requested = -1;
        const std::uint64_t now = pes6_now_us();
        for (int i = static_cast<int>(kMaxChannels) - 1; i >= 0; --i) {
            if (!g_channels[static_cast<std::size_t>(i)].reserved &&
                !channel_busy(g_channels[static_cast<std::size_t>(i)], now)) {
                requested = i;
                break;
            }
        }
        if (requested < 0) { set_ret(ctx, kAudioErrNoChannels); return 0; }
    }
    if (requested >= static_cast<std::int32_t>(kMaxChannels)) {
        set_ret(ctx, kAudioErrInvalidChannel);
        return 0;
    }
    AudioChannel &ch = g_channels[static_cast<std::size_t>(requested)];
    if (ch.reserved) { set_ret(ctx, kAudioErrInvalidChannel); return 0; }
    if (sample_count == 0u || (sample_count & 63u) != 0u || sample_count > 65536u - 64u) {
        set_ret(ctx, kAudioErrSize);
        return 0;
    }
    if (format > 1u) { set_ret(ctx, kAudioErrInvalidFormat); return 0; }
    ch.reserved = true;
    ch.sample_count = sample_count;
    ch.format = format;
    ch.left_volume = 0x8000;
    ch.right_volume = 0x8000;
    audio_log("ChReserve(%d, %u, %u) -> %d", requested, sample_count, format, requested);
    set_ret(ctx, static_cast<std::uint32_t>(requested));
    return 0;
}

std::uint32_t audio_ch_release(Runtime &, AllegrexContext &ctx) {
    AudioChannel *ch = channel_at(ctx.gpr[4]);
    if (ch == nullptr || !ch->reserved) { set_ret(ctx, kAudioErrNotReserved); return 0; }
    // Como PPSSPP: solo se libera la reserva. El buffer que ya suena termina
    // (end_us se mantiene) y el canal no vuelve a estar libre hasta entonces.
    ch->reserved = false;
    ch->sample_count = 0;
    set_ret(ctx, 0u);
    return 0;
}

std::uint32_t audio_output_common(Runtime &rt, AllegrexContext &ctx, bool panned,
                                  bool blocking) {
    const std::uint32_t index = ctx.gpr[4];
    int left;
    int right;
    std::uint32_t address;
    if (panned) {
        left = static_cast<std::int32_t>(ctx.gpr[5]);
        right = static_cast<std::int32_t>(ctx.gpr[6]);
        address = ctx.gpr[7];
        if (static_cast<std::uint32_t>(left | right) > 0xFFFFu) {
            set_ret(ctx, kAudioErrInvalidVolume);
            return 0;
        }
    } else {
        left = right = static_cast<std::int32_t>(ctx.gpr[5]);
        address = ctx.gpr[6];
        // Un volumen negativo significa "no cambies este lado", igual que en
        // sceAudioOutputPanned.
        if (left > 0xFFFF) {
            set_ret(ctx, kAudioErrInvalidVolume);
            return 0;
        }
    }
    AudioChannel *ch = channel_at(index);
    if (ch == nullptr) { set_ret(ctx, kAudioErrInvalidChannel); return 0; }
    if (!ch->reserved) { set_ret(ctx, kAudioErrNotInit); return 0; }
    // Un solo buffer por canal, como PPSSPP: si aun suena el anterior, la
    // variante no bloqueante devuelve CHANNEL_BUSY (el juego lo sondea con
    // GetChannelRestLength) y la bloqueante espera a que termine.
    std::uint64_t now = pes6_now_us();
    std::uint64_t start = now;
    if (channel_busy(*ch, now)) {
        static unsigned busy_log = 0;
        if (busy_log++ < 20u) {
            std::fprintf(stderr, "[audio] busy ch=%u rest=%u frames%s\n", index,
                         channel_remaining_frames(*ch, now),
                         blocking ? " (espera)" : " (devuelve 0x80260004)");
        }
        if (!blocking) { set_ret(ctx, kAudioErrBusy); return 0; }
        // Cola de un buffer, como el hardware/PPSSPP: el bloque se acepta ya,
        // empieza a sonar cuando acaba el anterior y el hilo duerme hasta
        // entonces. Antes habia aqui un `while (busy) pes6_delay_us(...)`:
        // pes6_delay_us solo marca el bloqueo y pide el yield, no espera, asi
        // que el bucle giraba en el hilo del host hasta que pasaba el tiempo
        // real. Con At3 (prioridad 0x10) primero, eso congelaba al resto de
        // hilos (psmf del video incluidos): pantalla negra.
        start = ch->end_us;
        pes6_delay_us(rt, ch->end_us - now);
    }
    if (left >= 0) ch->left_volume = left;
    if (right >= 0) ch->right_volume = right;
    {
        // Pico del buffer que el juego manda a sceAudio (0 = silencio).
        static unsigned n = 0;
        if (n < 20u || n % 100u == 0u) {
            const std::size_t canales = ch->format == 1u ? 1u : 2u;
            const auto *p = reinterpret_cast<const std::int16_t *>(rt.memory().raw_pointer(
                address, ch->sample_count * canales * sizeof(std::int16_t)));
            int pico = 0;
            if (p != nullptr) {
                for (std::size_t i = 0; i < ch->sample_count * canales; ++i) {
                    const int v = p[i] < 0 ? -int(p[i]) : int(p[i]);
                    if (v > pico) pico = v;
                }
            }
            std::fprintf(stderr, "[audio] out #%u ch=%u frames=%u formato=%u pico=%d\n",
                         n, index, ch->sample_count, ch->format, pico);
        }
        ++n;
    }
    emit_guest_audio(rt, address, ch->sample_count, ch->format == 1u,
                     ch->left_volume < 0 ? 0x8000 : ch->left_volume,
                     ch->right_volume < 0 ? 0x8000 : ch->right_volume);
    channel_start(*ch, ch->sample_count, start);
    set_ret(ctx, ch->sample_count);
    return 0;
}

std::uint32_t audio_output_blocking(Runtime &rt, AllegrexContext &ctx) {
    return audio_output_common(rt, ctx, false, true);
}

std::uint32_t audio_output(Runtime &rt, AllegrexContext &ctx) {
    return audio_output_common(rt, ctx, false, false);
}

std::uint32_t audio_output_panned(Runtime &rt, AllegrexContext &ctx) {
    return audio_output_common(rt, ctx, true, false);
}

std::uint32_t audio_output_panned_blocking(Runtime &rt, AllegrexContext &ctx) {
    return audio_output_common(rt, ctx, true, true);
}

std::uint32_t audio_set_data_len(Runtime &, AllegrexContext &ctx) {
    AudioChannel *ch = channel_at(ctx.gpr[4]);
    const std::uint32_t length = ctx.gpr[5];
    if (ch == nullptr) { set_ret(ctx, kAudioErrInvalidChannel); return 0; }
    if (length == 0u || (length & 63u) != 0u || length > 65536u - 64u) {
        set_ret(ctx, kAudioErrSize);
        return 0;
    }
    if (channel_busy(*ch, pes6_now_us())) { set_ret(ctx, kAudioErrBusy); return 0; }
    if (!ch->reserved) { set_ret(ctx, kAudioErrNotInit); return 0; }
    ch->sample_count = length;
    set_ret(ctx, 0u);
    return 0;
}

std::uint32_t audio_change_config(Runtime &, AllegrexContext &ctx) {
    AudioChannel *ch = channel_at(ctx.gpr[4]);
    if (ch == nullptr) { set_ret(ctx, kAudioErrInvalidChannel); return 0; }
    if (channel_busy(*ch, pes6_now_us())) { set_ret(ctx, kAudioErrBusy); return 0; }
    if (!ch->reserved) { set_ret(ctx, kAudioErrNotReserved); return 0; }
    if (ctx.gpr[5] > 1u) { set_ret(ctx, kAudioErrInvalidFormat); return 0; }
    ch->format = ctx.gpr[5];
    set_ret(ctx, 0u);
    return 0;
}

std::uint32_t audio_change_volume(Runtime &, AllegrexContext &ctx) {
    AudioChannel *ch = channel_at(ctx.gpr[4]);
    if (ch == nullptr) { set_ret(ctx, kAudioErrInvalidChannel); return 0; }
    const std::int32_t left = static_cast<std::int32_t>(ctx.gpr[5]);
    const std::int32_t right = static_cast<std::int32_t>(ctx.gpr[6]);
    if (left > 0xFFFF || right > 0xFFFF) { set_ret(ctx, kAudioErrInvalidVolume); return 0; }
    if (left >= 0) ch->left_volume = left;
    if (right >= 0) ch->right_volume = right;
    set_ret(ctx, 0u);
    return 0;
}

std::uint32_t audio_rest_length(Runtime &, AllegrexContext &ctx) {
    AudioChannel *ch = channel_at(ctx.gpr[4]);
    if (ch == nullptr) { set_ret(ctx, kAudioErrInvalidChannel); return 0; }
    // Frames que le quedan al buffer en curso (PPSSPP: remainingSamples, mas el
    // buffer en espera si hay un hilo bloqueado; aqui el modelo es de un solo
    // buffer por canal). 0 = canal libre.
    set_ret(ctx, channel_remaining_frames(*ch, pes6_now_us()));
    return 0;
}

// ------------------------------------------------------------- sceSasCore

enum class Curve : int {
    LinearIncrease = 0,
    LinearDecrease = 1,
    LinearBent = 2,
    ExpDecrease = 3,
    ExpIncrease = 4,
    Direct = 5,
};

enum class EnvState { Off, Attack, Decay, Sustain, Release };

struct Envelope {
    int attack_rate = 0x1C000000;
    int decay_rate = 0x7FFFFFFF;
    int sustain_rate = 0;
    int release_rate = 0x10000000;
    int sustain_level = 0x40000000;
    Curve attack_type = Curve::LinearIncrease;
    Curve decay_type = Curve::ExpDecrease;
    Curve sustain_type = Curve::LinearDecrease;
    Curve release_type = Curve::LinearDecrease;
    std::int64_t height = 0;
    EnvState state = EnvState::Off;

    [[nodiscard]] int height_value() const {
        return static_cast<int>(std::clamp<std::int64_t>(height, 0, kSasEnvelopeMax));
    }

    void walk(Curve type, int rate) {
        switch (type) {
        case Curve::LinearIncrease: height += rate; break;
        case Curve::LinearDecrease: height -= rate; break;
        case Curve::LinearBent:
            height += height <= kSasEnvelopeMax * 3 / 4 ? rate : rate / 4;
            break;
        case Curve::ExpDecrease: {
            std::int64_t delta = height - kSasEnvelopeMax;
            delta += (-delta * rate) >> 32;
            height = delta + kSasEnvelopeMax - (rate + 3) / 4;
            break;
        }
        case Curve::ExpIncrease: {
            std::int64_t delta = height - kSasEnvelopeMax;
            delta += (-delta * rate) >> 32;
            height = delta + 0x4000 + kSasEnvelopeMax;
            break;
        }
        case Curve::Direct: height = rate; break;
        }
    }

    void step() {
        switch (state) {
        case EnvState::Attack:
            walk(attack_type, attack_rate);
            if (height >= kSasEnvelopeMax || height < 0) state = EnvState::Decay;
            break;
        case EnvState::Decay:
            walk(decay_type, decay_rate);
            if (height < sustain_level) state = EnvState::Sustain;
            break;
        case EnvState::Sustain:
            walk(sustain_type, sustain_rate);
            if (height <= 0) { height = 0; state = EnvState::Release; }
            break;
        case EnvState::Release:
            walk(release_type, release_rate);
            if (height <= 0) { height = 0; state = EnvState::Off; }
            break;
        default:
            break;
        }
    }

    void key_on() { height = 0; state = EnvState::Attack; }
    void key_off() { if (state != EnvState::Off) state = EnvState::Release; }
    void end() { height = 0; state = EnvState::Off; }
    [[nodiscard]] bool ended() const { return state == EnvState::Off; }
};

int simple_rate(int value) {
    const int n = value & 0x7F;
    if (n == 0x7F) return 0;
    int rate = ((7 - (n & 3)) << 26) >> (n >> 2);
    return rate == 0 ? 1 : rate;
}

int exponent_rate(int value) {
    const int n = value & 0x7F;
    if (n == 0x7F) return 0;
    int rate = ((7 - (n & 3)) << 24) >> (n >> 2);
    return rate == 0 ? 1 : rate;
}

enum class VoiceType { Off, Vag, Noise };

struct SasVoice {
    VoiceType type = VoiceType::Vag;
    bool playing = false;
    bool paused = false;
    bool on = false;
    Envelope envelope;

    std::uint32_t vag_address = 0;
    std::uint32_t vag_size = 0;
    bool loop = false;

    int pitch = kSasPitchBase;
    int volume_left = kSasVolumeMax;
    int volume_right = kSasVolumeMax;
    int effect_left = kSasVolumeMax;
    int effect_right = kSasVolumeMax;

    int noise_frequency = 0;
    std::uint32_t noise_state = 0x1234567u;

    // Decoder PS-ADPCM en bloques de 16 B / 28 muestras.
    std::uint32_t block = 0;
    std::uint32_t block_count = 0;
    std::uint32_t loop_start = 0;
    bool loop_pending = false;
    bool ended = true;
    std::int16_t block_samples[28]{};
    int block_position = 28;
    int history_1 = 0;
    int history_2 = 0;

    // Resampling 12.12 con interpolacion lineal.
    int last_sample = 0;
    int current_sample = 0;
    std::uint32_t fraction = 0;

    void reset_decoder() {
        block = 0;
        block_count = vag_size / 16u;
        loop_start = 0;
        loop_pending = false;
        ended = block_count == 0u;
        block_position = 28;
        history_1 = 0;
        history_2 = 0;
        fraction = 0;
        last_sample = 0;
        current_sample = 0;
    }
};

struct SasCore {
    bool initialized = false;
    std::uint32_t grain = kSasGrainDefault;
    std::uint32_t sample_rate = kSampleRate;
    std::uint32_t output_mode = 0;
    std::array<SasVoice, kMaxSasVoices> voices{};
    std::vector<std::int32_t> mix;

    void reset() {
        initialized = false;
        grain = kSasGrainDefault;
        sample_rate = kSampleRate;
        output_mode = 0;
        mix.clear();
        for (auto &voice : voices) voice = SasVoice{};
    }
};

std::map<std::uint32_t, SasCore> g_sas;

SasCore *sas_at(std::uint32_t address) {
    const auto it = g_sas.find(address);
    return it == g_sas.end() ? nullptr : &it->second;
}

SasVoice *sas_voice(SasCore *core, std::int32_t index) {
    if (core == nullptr || index < 0 || index >= static_cast<std::int32_t>(kMaxSasVoices)) return nullptr;
    return &core->voices[static_cast<std::size_t>(index)];
}

const std::int16_t *sas_coefficients(int predictor) {
    static const std::int16_t table[16][2] = {
        {0, 0}, {60, 0}, {115, 52}, {98, 55}, {122, 60},
        {0, 0}, {0, 0}, {52, 0}, {55, 2}, {60, 125},
        {0, 0}, {0, 91}, {0, 0}, {2, 216}, {125, 6}, {0, 151},
    };
    return table[predictor & 15];
}

// Decodifica el siguiente bloque PS-ADPCM. Devuelve false al llegar al final.
bool vag_decode_block(Runtime &rt, SasVoice &voice) {
    while (voice.block_position >= 28) {
        if (voice.ended) return false;
        if (voice.loop_pending) {
            voice.loop_pending = false;
            voice.block = voice.loop_start + 1u;
            if (voice.block >= voice.block_count) voice.block = 0;
        }
        if (voice.block >= voice.block_count) {
            voice.ended = true;
            return false;
        }
        const auto *block = rt.memory().raw_pointer(voice.vag_address + voice.block * 16u, 16u);
        if (block == nullptr) {
            voice.ended = true;
            return false;
        }
        const int header = block[0];
        const int flags = block[1];
        if (flags == 7) {
            voice.ended = true;
            return false;
        }
        if (flags == 6) voice.loop_start = voice.block;
        if (flags == 3 && voice.loop) voice.loop_pending = true;

        const int predictor = header >> 4;
        const int shift = header & 15;
        const std::int16_t *coefficients = sas_coefficients(predictor);
        const int coefficient_1 = coefficients[0];
        const int coefficient_2 = -coefficients[1];
        int s1 = voice.history_1;
        int s2 = voice.history_2;
        for (int i = 0; i < 28; i += 2) {
            const int packed = block[2 + i / 2];
            const int sample_1 = static_cast<std::int16_t>((packed & 0x0F) << 12) >> shift;
            const int sample_2 = static_cast<std::int16_t>((packed & 0xF0) << 8) >> shift;
            s2 = std::clamp(sample_1 + ((s1 * coefficient_1 + s2 * coefficient_2) >> 6), -32768, 32767);
            s1 = std::clamp(sample_2 + ((s2 * coefficient_1 + s1 * coefficient_2) >> 6), -32768, 32767);
            voice.block_samples[i] = static_cast<std::int16_t>(s2);
            voice.block_samples[i + 1] = static_cast<std::int16_t>(s1);
        }
        voice.history_1 = s1;
        voice.history_2 = s2;
        voice.block_position = 0;
        ++voice.block;
    }
    return true;
}

std::int16_t vag_next_sample(Runtime &rt, SasVoice &voice) {
    if (!vag_decode_block(rt, voice)) return 0;
    return voice.block_samples[voice.block_position++];
}

std::int16_t noise_next_sample(SasVoice &voice) {
    // xorshift32: ruido blanco suficiente para los efectos de percusion.
    std::uint32_t x = voice.noise_state;
    x ^= x << 13u;
    x ^= x >> 17u;
    x ^= x << 5u;
    voice.noise_state = x;
    return static_cast<std::int16_t>(x >> 16u);
}

void render_voice(Runtime &rt, SasVoice &voice, std::int32_t *mix, std::size_t frames) {
    for (std::size_t i = 0; i < frames; ++i) {
        int sample = voice.last_sample;
        const int delta = voice.current_sample - voice.last_sample;
        sample += (delta * static_cast<int>(voice.fraction)) >> 12;

        int envelope = voice.envelope.height_value();
        voice.envelope.step();
        envelope = (envelope + (1 << 14)) >> 15;
        sample = (sample * envelope + (1 << 14)) >> 15;

        mix[i * 2u] += (sample * voice.volume_left) >> 12;
        mix[i * 2u + 1u] += (sample * voice.volume_right) >> 12;

        voice.fraction += static_cast<std::uint32_t>(voice.pitch);
        while (voice.fraction >= 0x1000u) {
            voice.fraction -= 0x1000u;
            voice.last_sample = voice.current_sample;
            voice.current_sample = voice.type == VoiceType::Noise
                ? noise_next_sample(voice)
                : vag_next_sample(rt, voice);
        }
    }

    if (voice.ended) {
        voice.envelope.end();
        voice.playing = false;
        voice.on = false;
    } else if (voice.envelope.ended()) {
        voice.playing = false;
        voice.on = false;
    }
}

std::uint32_t sas_init(Runtime &, AllegrexContext &ctx) {
    const std::uint32_t address = ctx.gpr[4];
    const std::uint32_t grain = ctx.gpr[5];
    const std::uint32_t max_voices = ctx.gpr[6];
    const std::uint32_t output_mode = ctx.gpr[7];
    const std::uint32_t sample_rate = ctx.gpr[8];

    if (address == 0u || (address & 0x3Fu) != 0u) { set_ret(ctx, kSasErrBadAddress); return 0; }
    if (max_voices == 0u || max_voices > kMaxSasVoices) { set_ret(ctx, kSasErrInvalidMaxVoices); return 0; }
    if (grain < 0x40u || grain > 0x800u || (grain & 0x1Fu) != 0u) {
        set_ret(ctx, kSasErrInvalidGrain);
        return 0;
    }
    if (output_mode > 1u) { set_ret(ctx, kSasErrInvalidOutputMode); return 0; }
    if (sample_rate != kSampleRate) { set_ret(ctx, kSasErrInvalidSampleRate); return 0; }

    SasCore &core = g_sas[address];
    core.reset();
    core.initialized = true;
    core.grain = grain;
    core.sample_rate = sample_rate;
    core.output_mode = output_mode;
    core.mix.assign(grain * 2u, 0);
    audio_log("SasInit(0x%08X, grain=%u, voices=%u, mode=%u, rate=%u)",
              address, grain, max_voices, output_mode, sample_rate);
    set_ret(ctx, 0u);
    return 0;
}

std::uint32_t sas_core_mix(Runtime &rt, AllegrexContext &ctx, bool with_input) {
    SasCore *core = sas_at(ctx.gpr[4]);
    const std::uint32_t output = ctx.gpr[5];
    if (core == nullptr || !core->initialized) { set_ret(ctx, kSasErrNotInit); return 0; }
    if (core->output_mode != 0u) { set_ret(ctx, kSasErrInvalidOutputMode); return 0; }

    const std::size_t frames = core->grain;
    const std::size_t bytes = frames * 2u * sizeof(std::int16_t);
    auto *out = reinterpret_cast<std::int16_t *>(rt.memory().raw_pointer(output, bytes));
    if (out == nullptr) { set_ret(ctx, kSasErrInvalidParameter); return 0; }

    int left_volume = kSasVolumeMax;
    int right_volume = kSasVolumeMax;
    const std::int16_t *input = nullptr;
    if (with_input) {
        left_volume = static_cast<std::int32_t>(ctx.gpr[6]);
        right_volume = static_cast<std::int32_t>(ctx.gpr[7]);
        if (left_volume < 0 || right_volume < 0 ||
            left_volume > kSasVolumeMax || right_volume > kSasVolumeMax) {
            set_ret(ctx, kSasErrInvalidVolume);
            return 0;
        }
        input = reinterpret_cast<const std::int16_t *>(rt.memory().raw_pointer(output, bytes));
    }

    std::fill(core->mix.begin(), core->mix.end(), 0);
    for (auto &voice : core->voices) {
        if (voice.playing && !voice.paused) render_voice(rt, voice, core->mix.data(), frames);
    }

    for (std::size_t i = 0; i < frames; ++i) {
        int left = core->mix[i * 2u];
        int right = core->mix[i * 2u + 1u];
        if (input != nullptr) {
            left += (input[i * 2u] * left_volume) >> 12;
            right += (input[i * 2u + 1u] * right_volume) >> 12;
        }
        out[i * 2u] = static_cast<std::int16_t>(std::clamp(left, -32768, 32767));
        out[i * 2u + 1u] = static_cast<std::int16_t>(std::clamp(right, -32768, 32767));
    }
    {
        // Diagnostico del mix: si el pico es 0 no hay SFX que oir aunque el
        // juego llame a SasCore (voces sin key-on o VAG mal decodificado).
        static unsigned n = 0;
        if (n < 30u || n % 200u == 0u) {
            int pico = 0;
            int voces = 0;
            for (std::size_t i = 0; i < frames * 2u; ++i) {
                const int v = out[i] < 0 ? -int(out[i]) : int(out[i]);
                if (v > pico) pico = v;
            }
            for (const auto &voice : core->voices) {
                if (voice.playing && !voice.paused) ++voces;
            }
            std::fprintf(stderr, "[sas] mix #%u voces=%d frames=%zu pico=%d\n", n,
                         voces, frames, pico);
        }
        ++n;
    }
    set_ret(ctx, 0u);
    return 0;
}

std::uint32_t sas_core(Runtime &rt, AllegrexContext &ctx) {
    return sas_core_mix(rt, ctx, false);
}

std::uint32_t sas_core_with_mix(Runtime &rt, AllegrexContext &ctx) {
    return sas_core_mix(rt, ctx, true);
}

std::uint32_t sas_set_voice(Runtime &, AllegrexContext &ctx) {
    SasCore *core = sas_at(ctx.gpr[4]);
    SasVoice *voice = sas_voice(core, static_cast<std::int32_t>(ctx.gpr[5]));
    const std::uint32_t address = ctx.gpr[6];
    const std::uint32_t size = ctx.gpr[7];
    const std::uint32_t loop = ctx.gpr[8];
    if (voice == nullptr) { set_ret(ctx, kSasErrInvalidVoice); return 0; }
    if (size == 0u || (size & 0xFu) != 0u) { set_ret(ctx, kSasErrInvalidParameter); return 0; }
    if (loop > 1u) { set_ret(ctx, kSasErrInvalidLoop); return 0; }
    if (address == 0u || size > 0x1000000u) { set_ret(ctx, kSasErrInvalidParameter); return 0; }
    voice->type = VoiceType::Vag;
    voice->vag_address = address;
    voice->vag_size = size;
    voice->loop = loop != 0u;
    voice->reset_decoder();
    set_ret(ctx, 0u);
    return 0;
}

std::uint32_t sas_set_pitch(Runtime &, AllegrexContext &ctx) {
    SasCore *core = sas_at(ctx.gpr[4]);
    SasVoice *voice = sas_voice(core, static_cast<std::int32_t>(ctx.gpr[5]));
    const std::int32_t pitch = static_cast<std::int32_t>(ctx.gpr[6]);
    if (voice == nullptr) { set_ret(ctx, kSasErrInvalidVoice); return 0; }
    if (pitch < 0 || pitch > kSasPitchMax) { set_ret(ctx, kSasErrInvalidPitch); return 0; }
    voice->pitch = pitch;
    set_ret(ctx, 0u);
    return 0;
}

std::uint32_t sas_set_volume(Runtime &, AllegrexContext &ctx) {
    SasCore *core = sas_at(ctx.gpr[4]);
    SasVoice *voice = sas_voice(core, static_cast<std::int32_t>(ctx.gpr[5]));
    const std::int32_t left = static_cast<std::int32_t>(ctx.gpr[6]);
    const std::int32_t right = static_cast<std::int32_t>(ctx.gpr[7]);
    const std::int32_t effect_left = static_cast<std::int32_t>(ctx.gpr[8]);
    const std::int32_t effect_right = static_cast<std::int32_t>(ctx.gpr[9]);
    if (voice == nullptr) { set_ret(ctx, kSasErrInvalidVoice); return 0; }
    if (std::abs(left) > kSasVolumeMax || std::abs(right) > kSasVolumeMax ||
        std::abs(effect_left) > kSasVolumeMax || std::abs(effect_right) > kSasVolumeMax) {
        set_ret(ctx, kSasErrInvalidVolume);
        return 0;
    }
    voice->volume_left = left;
    voice->volume_right = right;
    voice->effect_left = effect_left;
    voice->effect_right = effect_right;
    set_ret(ctx, 0u);
    return 0;
}

std::uint32_t sas_set_noise(Runtime &, AllegrexContext &ctx) {
    SasCore *core = sas_at(ctx.gpr[4]);
    SasVoice *voice = sas_voice(core, static_cast<std::int32_t>(ctx.gpr[5]));
    const std::int32_t frequency = static_cast<std::int32_t>(ctx.gpr[6]);
    if (voice == nullptr) { set_ret(ctx, kSasErrInvalidVoice); return 0; }
    if (frequency < 0 || frequency >= 64) { set_ret(ctx, kSasErrInvalidNoise); return 0; }
    voice->type = VoiceType::Noise;
    voice->noise_frequency = frequency;
    voice->noise_state = 0x1234567u ^ static_cast<std::uint32_t>(frequency * 2654435761u);
    set_ret(ctx, 0u);
    return 0;
}

std::uint32_t sas_set_key_on(Runtime &rt, AllegrexContext &ctx) {
    SasCore *core = sas_at(ctx.gpr[4]);
    SasVoice *voice = sas_voice(core, static_cast<std::int32_t>(ctx.gpr[5]));
    if (voice == nullptr) { set_ret(ctx, kSasErrInvalidVoice); return 0; }
    if (voice->paused || voice->on) { set_ret(ctx, kSasErrVoicePaused); return 0; }
    voice->reset_decoder();
    voice->envelope.key_on();
    voice->playing = true;
    voice->on = true;
    voice->paused = false;
    voice->fraction = 0;
    if (voice->type == VoiceType::Noise) {
        voice->ended = false;
        voice->last_sample = 0;
        voice->current_sample = 0;
    } else {
        // Precarga dos muestras: la interpolacion empieza en la primera y el
        // primer frame no repite el valor inicial.
        voice->last_sample = vag_next_sample(rt, *voice);
        voice->current_sample = vag_next_sample(rt, *voice);
    }
    set_ret(ctx, 0u);
    return 0;
}

std::uint32_t sas_set_key_off(Runtime &, AllegrexContext &ctx) {
    SasCore *core = sas_at(ctx.gpr[4]);
    SasVoice *voice = sas_voice(core, static_cast<std::int32_t>(ctx.gpr[5]));
    if (voice == nullptr) { set_ret(ctx, kSasErrInvalidVoice); return 0; }
    if (voice->paused || !voice->on) { set_ret(ctx, kSasErrVoicePaused); return 0; }
    voice->on = false;
    voice->envelope.key_off();
    set_ret(ctx, 0u);
    return 0;
}

std::uint32_t sas_set_adsr(Runtime &, AllegrexContext &ctx) {
    SasCore *core = sas_at(ctx.gpr[4]);
    SasVoice *voice = sas_voice(core, static_cast<std::int32_t>(ctx.gpr[5]));
    if (voice == nullptr) { set_ret(ctx, kSasErrInvalidVoice); return 0; }
    const std::uint32_t flag = ctx.gpr[6];
    const std::int32_t a = static_cast<std::int32_t>(ctx.gpr[7]);
    const std::int32_t d = static_cast<std::int32_t>(ctx.gpr[8]);
    const std::int32_t s = static_cast<std::int32_t>(ctx.gpr[9]);
    const std::int32_t r = static_cast<std::int32_t>(ctx.gpr[10]);
    const std::uint32_t invalid = (a < 0 ? 1u : 0u) | (d < 0 ? 2u : 0u) |
                                  (s < 0 ? 4u : 0u) | (r < 0 ? 8u : 0u);
    if ((invalid & flag) != 0u) { set_ret(ctx, kSasErrInvalidAdsrRate); return 0; }
    Envelope &env = voice->envelope;
    if (flag & 1u) env.attack_rate = a;
    if (flag & 2u) env.decay_rate = d;
    if (flag & 4u) env.sustain_rate = s;
    if (flag & 8u) env.release_rate = r;
    set_ret(ctx, 0u);
    return 0;
}

std::uint32_t sas_set_adsr_mode(Runtime &, AllegrexContext &ctx) {
    SasCore *core = sas_at(ctx.gpr[4]);
    SasVoice *voice = sas_voice(core, static_cast<std::int32_t>(ctx.gpr[5]));
    if (voice == nullptr) { set_ret(ctx, kSasErrInvalidVoice); return 0; }
    const std::uint32_t flag = ctx.gpr[6];
    const std::uint32_t a = ctx.gpr[7] & ~0x80000000u;
    const std::uint32_t d = ctx.gpr[8] & ~0x80000000u;
    const std::uint32_t s = ctx.gpr[9] & ~0x80000000u;
    const std::uint32_t r = ctx.gpr[10] & ~0x80000000u;
    std::uint32_t invalid = 0;
    if (a > 5u || (a & 1u) != 0u) invalid |= 1u;
    if (d > 5u || (d & 1u) != 1u) invalid |= 2u;
    if (s > 5u) invalid |= 4u;
    if (r > 5u || (r & 1u) != 1u) invalid |= 8u;
    if ((invalid & flag) != 0u) {
        set_ret(ctx, a == 5u && d == 5u && s == 5u && r == 5u ? 0u : kSasErrInvalidCurve);
        return 0;
    }
    Envelope &env = voice->envelope;
    if (flag & 1u) env.attack_type = static_cast<Curve>(a);
    if (flag & 2u) env.decay_type = static_cast<Curve>(d);
    if (flag & 4u) env.sustain_type = static_cast<Curve>(s);
    if (flag & 8u) env.release_type = static_cast<Curve>(r);
    set_ret(ctx, 0u);
    return 0;
}

std::uint32_t sas_set_simple_adsr(Runtime &, AllegrexContext &ctx) {
    SasCore *core = sas_at(ctx.gpr[4]);
    SasVoice *voice = sas_voice(core, static_cast<std::int32_t>(ctx.gpr[5]));
    if (voice == nullptr) { set_ret(ctx, kSasErrInvalidVoice); return 0; }
    const std::uint32_t env1 = ctx.gpr[6] & 0xFFFFu;
    const std::uint32_t env2 = ctx.gpr[7] & 0xFFFFu;
    if (((env2 >> 13u) & 1u) != 0u) { set_ret(ctx, kSasErrInvalidCurve); return 0; }

    Envelope &env = voice->envelope;
    env.attack_rate = simple_rate(static_cast<int>(env1 >> 8u));
    env.attack_type = (env1 & 0x8000u) == 0u ? Curve::LinearIncrease : Curve::LinearBent;
    const int decay = static_cast<int>((env1 >> 4u) & 0xFu);
    env.decay_rate = decay == 0 ? 0x7FFFFFFF : static_cast<int>(0x80000000u >> decay);
    env.decay_type = Curve::ExpDecrease;
    env.sustain_type = static_cast<Curve>((env2 >> 14u) & 3u);
    env.sustain_rate = env.sustain_type == Curve::ExpDecrease
        ? exponent_rate(static_cast<int>(env2 >> 6u))
        : simple_rate(static_cast<int>(env2 >> 6u));
    env.release_type = (env2 & 0x20u) == 0u ? Curve::LinearDecrease : Curve::ExpDecrease;
    const int release = static_cast<int>(env2 & 0x1Fu);
    if (release == 31) env.release_rate = 0;
    else if (env.release_type == Curve::LinearDecrease) {
        if (release == 30) env.release_rate = 0x40000000;
        else if (release == 29) env.release_rate = 1;
        else env.release_rate = static_cast<int>(0x10000000u >> release);
    } else {
        env.release_rate = release == 0 ? 0x7FFFFFFF : static_cast<int>(0x80000000u >> release);
    }
    env.sustain_level = static_cast<int>(((env1 & 0xFu) + 1u) << 26u);
    set_ret(ctx, 0u);
    return 0;
}

std::uint32_t sas_set_sl(Runtime &, AllegrexContext &ctx) {
    SasCore *core = sas_at(ctx.gpr[4]);
    SasVoice *voice = sas_voice(core, static_cast<std::int32_t>(ctx.gpr[5]));
    if (voice == nullptr) { set_ret(ctx, kSasErrInvalidVoice); return 0; }
    voice->envelope.sustain_level = static_cast<int>(ctx.gpr[6]);
    set_ret(ctx, 0u);
    return 0;
}

std::uint32_t sas_get_envelope_height(Runtime &, AllegrexContext &ctx) {
    SasCore *core = sas_at(ctx.gpr[4]);
    SasVoice *voice = sas_voice(core, static_cast<std::int32_t>(ctx.gpr[5]));
    if (voice == nullptr) { set_ret(ctx, kSasErrInvalidVoice); return 0; }
    set_ret(ctx, static_cast<std::uint32_t>(voice->envelope.height_value()));
    return 0;
}

std::uint32_t sas_get_end_flag(Runtime &, AllegrexContext &ctx) {
    SasCore *core = sas_at(ctx.gpr[4]);
    if (core == nullptr || !core->initialized) { set_ret(ctx, kSasErrNotInit); return 0; }
    std::uint32_t flag = 0;
    for (std::size_t i = 0; i < kMaxSasVoices; ++i) {
        if (!core->voices[i].playing) flag |= 1u << i;
    }
    set_ret(ctx, flag);
    return 0;
}

std::uint32_t sas_get_pause_flag(Runtime &, AllegrexContext &ctx) {
    SasCore *core = sas_at(ctx.gpr[4]);
    if (core == nullptr || !core->initialized) { set_ret(ctx, kSasErrNotInit); return 0; }
    std::uint32_t flag = 0;
    for (std::size_t i = 0; i < kMaxSasVoices; ++i) {
        if (core->voices[i].paused) flag |= 1u << i;
    }
    set_ret(ctx, flag);
    return 0;
}

std::uint32_t sas_set_pause(Runtime &, AllegrexContext &ctx) {
    SasCore *core = sas_at(ctx.gpr[4]);
    if (core == nullptr || !core->initialized) { set_ret(ctx, kSasErrNotInit); return 0; }
    std::uint32_t mask = ctx.gpr[5];
    const bool pause = ctx.gpr[6] != 0u;
    for (std::size_t i = 0; i < kMaxSasVoices && mask != 0u; ++i, mask >>= 1u) {
        if ((mask & 1u) != 0u) core->voices[i].paused = pause;
    }
    set_ret(ctx, 0u);
    return 0;
}

std::uint32_t sas_rev_type(Runtime &, AllegrexContext &ctx) {
    SasCore *core = sas_at(ctx.gpr[4]);
    if (core == nullptr || !core->initialized) { set_ret(ctx, kSasErrNotInit); return 0; }
    const std::int32_t type = static_cast<std::int32_t>(ctx.gpr[5]);
    if (type < -1 || type > 8) { set_ret(ctx, kSasErrRevInvalidType); return 0; }
    set_ret(ctx, 0u);
    return 0;
}

std::uint32_t sas_rev_param(Runtime &, AllegrexContext &ctx) {
    SasCore *core = sas_at(ctx.gpr[4]);
    if (core == nullptr || !core->initialized) { set_ret(ctx, kSasErrNotInit); return 0; }
    const std::int32_t delay = static_cast<std::int32_t>(ctx.gpr[5]);
    const std::int32_t feedback = static_cast<std::int32_t>(ctx.gpr[6]);
    if (delay < 0 || delay >= 128) { set_ret(ctx, kSasErrRevInvalidDelay); return 0; }
    if (feedback < 0 || feedback >= 128) { set_ret(ctx, kSasErrRevInvalidFeedback); return 0; }
    set_ret(ctx, 0u);
    return 0;
}

std::uint32_t sas_rev_von(Runtime &, AllegrexContext &ctx) {
    SasCore *core = sas_at(ctx.gpr[4]);
    if (core == nullptr || !core->initialized) { set_ret(ctx, kSasErrNotInit); return 0; }
    set_ret(ctx, 0u);
    return 0;
}

std::uint32_t sas_rev_evol(Runtime &, AllegrexContext &ctx) {
    SasCore *core = sas_at(ctx.gpr[4]);
    if (core == nullptr || !core->initialized) { set_ret(ctx, kSasErrNotInit); return 0; }
    if (ctx.gpr[5] > kSasVolumeMax || ctx.gpr[6] > kSasVolumeMax) {
        set_ret(ctx, kSasErrRevInvalidVolume);
        return 0;
    }
    set_ret(ctx, 0u);
    return 0;
}

// ----------------------------------------------------------- sceAtrac3plus

struct AtracState {
    std::uint32_t data_address = 0;
    std::uint32_t capacity = 0;
    std::uint32_t buffered = 0;
    std::uint32_t second_address = 0;
    std::uint32_t second_size = 0;
    std::int32_t loop_count = 0;
    bool ended = false;
    // ATRAC3+ real. Si `decoded` es false el ID sigue en el modo de silencio
    // anterior (RIFF que no es ATRAC3/ATRAC3+ valido).
    bool decoded = false;
    atrac::Stream stream;
    std::vector<std::int16_t> pcm;  // 2048 frames estereo de respaldo
    std::uint32_t decode_calls = 0;
};

std::map<std::int32_t, AtracState> g_atrac;
std::int32_t g_next_atrac_id = 1;

AtracState *atrac_at(std::uint32_t id) {
    const auto it = g_atrac.find(static_cast<std::int32_t>(id));
    return it == g_atrac.end() ? nullptr : &it->second;
}

std::uint32_t atrac_set_data(Runtime &rt, AllegrexContext &ctx) {
    const std::uint32_t address = ctx.gpr[4];
    const std::uint32_t size = ctx.gpr[5];
    if (size < 0x100u) { set_ret(ctx, kAtracErrSizeTooSmall); return 0; }

    AtracState state;
    state.data_address = address;
    state.capacity = size;
    state.buffered = size;
    state.ended = false;
    state.pcm.assign(atrac::kFramesPerBlock * 2u, 0);

    // El buffer del guest puede ser mayor que el fichero: si el rango completo
    // no es contiguo, se sondea la cabecera (que dice el tamano real) y se
    // reintenta con ese tamano.
    const std::uint8_t *base = rt.memory().raw_pointer(address, size);
    std::size_t span = size;
    if (base == nullptr) {
        const std::size_t probe_len = std::min<std::size_t>(size, 4096u);
        const std::uint8_t *probe_ptr = rt.memory().raw_pointer(address, probe_len);
        atrac::StreamInfo probe;
        if (probe_ptr != nullptr && atrac::parse_stream(probe_ptr, probe_len, probe) &&
            probe.riff_size != 0u) {
            span = std::min<std::size_t>(size, probe.riff_size);
            base = rt.memory().raw_pointer(address, span);
        }
    }

    if (base != nullptr && state.stream.open(base, span)) {
        state.decoded = true;
        const atrac::StreamInfo &info = state.stream.info();
        audio_log("AtracSetDataAndGetID(0x%08X, %u): ATRAC3+ %u Hz %u ch, bloque %u B, "
                  "datos +%u (%u bloques), %u muestras, delay %d (primer valido %d)%s",
                  address, size, info.sample_rate, static_cast<unsigned>(info.channels),
                  static_cast<unsigned>(info.block_align),
                  info.data_offset, info.total_blocks, info.total_samples,
                  info.first_sample_offset, info.first_valid_sample,
                  info.has_loop ? ", smpl loop" : "");
    } else {
        audio_log("AtracSetDataAndGetID(0x%08X, %u) -> silencio (no es ATRAC3/ATRAC3+ valido a 44100 Hz)",
                  address, size);
    }

    const std::int32_t id = g_next_atrac_id++;
    g_atrac.emplace(id, std::move(state));
    set_ret(ctx, static_cast<std::uint32_t>(id));
    return 0;
}

std::uint32_t atrac_release(Runtime &, AllegrexContext &ctx) {
    if (g_atrac.erase(static_cast<std::int32_t>(ctx.gpr[4])) == 0u) {
        set_ret(ctx, kAtracErrNoId);
        return 0;
    }
    set_ret(ctx, 0u);
    return 0;
}

std::uint32_t atrac_get_stream_info(Runtime &rt, AllegrexContext &ctx) {
    AtracState *state = atrac_at(ctx.gpr[4]);
    if (state == nullptr) { set_ret(ctx, kAtracErrNoId); return 0; }
    if (state->decoded) {
        // Pista entera en memoria: no hay nada que anadir. PPSSPP devuelve el
        // buffer, 0 bytes escribibles y offset 0 en el estado ALL_DATA_LOADED.
        if (ctx.gpr[5] != 0u) rt.memory().store32(ctx.gpr[5], state->data_address);
        if (ctx.gpr[6] != 0u) rt.memory().store32(ctx.gpr[6], 0u);
        if (ctx.gpr[7] != 0u) rt.memory().store32(ctx.gpr[7], 0u);
    } else {
        if (ctx.gpr[5] != 0u) rt.memory().store32(ctx.gpr[5], state->data_address);
        if (ctx.gpr[6] != 0u) rt.memory().store32(ctx.gpr[6], state->capacity);
        if (ctx.gpr[7] != 0u) rt.memory().store32(ctx.gpr[7], 0u);
    }
    set_ret(ctx, 0u);
    return 0;
}

std::uint32_t atrac_add_stream(Runtime &, AllegrexContext &ctx) {
    AtracState *state = atrac_at(ctx.gpr[4]);
    if (state == nullptr) { set_ret(ctx, kAtracErrNoId); return 0; }
    const std::uint32_t bytes = ctx.gpr[5];
    if (state->decoded) {
        // Ya esta todo cargado; el hardware devuelve este error (y algunos
        // juegos llaman con 0, que no es un problema).
        set_ret(ctx, bytes == 0u ? 0u : kAtracErrAllDataLoaded);
        return 0;
    }
    if (bytes > state->capacity) { set_ret(ctx, kAtracErrAddDataTooBig); return 0; }
    state->buffered = std::min(state->capacity, state->buffered + bytes);
    state->ended = false;
    set_ret(ctx, 0u);
    return 0;
}

std::uint32_t atrac_get_remain_frame(Runtime &rt, AllegrexContext &ctx) {
    AtracState *state = atrac_at(ctx.gpr[4]);
    if (state == nullptr) { set_ret(ctx, kAtracErrNoId); return 0; }
    const std::uint32_t remain = state->decoded
        ? kAtracAllDataOnMemory
        : (state->ended ? 0u : std::max(1u, state->buffered / 8u));
    if (ctx.gpr[5] != 0u) rt.memory().store32(ctx.gpr[5], remain);
    set_ret(ctx, 0u);
    return 0;
}

std::uint32_t atrac_decode_data(Runtime &rt, AllegrexContext &ctx) {
    AtracState *state = atrac_at(ctx.gpr[4]);
    if (state == nullptr) { set_ret(ctx, kAtracErrNoId); return 0; }

    std::uint32_t samples = 0;
    std::uint32_t end = 1;
    std::uint32_t remains = 0;

    if (state->decoded && state->stream.is_open()) {
        const atrac::StreamInfo &info = state->stream.info();
        const std::uint8_t *base = rt.memory().raw_pointer(state->data_address, state->capacity);
        if (base == nullptr) {
            base = rt.memory().raw_pointer(state->data_address, info.data_offset + info.data_size);
        }

        // gpr[5] = buffer de salida s16 entrelazado. Un puntero nulo significa
        // "decodifica y descarta" (PPSSPP lo permite).
        std::int16_t *out = state->pcm.data();
        if (ctx.gpr[5] != 0u) {
            auto *guest = reinterpret_cast<std::int16_t *>(rt.memory().raw_pointer(
                ctx.gpr[5], atrac::kFramesPerBlock * 2u * sizeof(std::int16_t)));
            if (guest != nullptr) out = guest;
        }

        bool finished = true;
        std::size_t frames = 0;
        if (base != nullptr) {
            frames = state->stream.decode(base + info.data_offset, info.data_size, out,
                                          atrac::kFramesPerBlock, finished);
        }

        samples = static_cast<std::uint32_t>(frames);
        end = finished ? 1u : 0u;
        remains = kAtracAllDataOnMemory;
        if (state->decode_calls < 2u) {
            audio_log("AtracDecodeData(id=%u): %llu muestras, end=%u, quedan %u muestras (%u bloques)",
                      ctx.gpr[4], static_cast<unsigned long long>(frames), end,
                      state->stream.samples_remaining(), state->stream.blocks_remaining());
        }
        ++state->decode_calls;
    } else {
        // Fallback: RIFF no soportado. Se declara el final para que el juego no
        // espere datos que nunca van a llegar.
        state->ended = true;
    }

    if (ctx.gpr[6] != 0u) rt.memory().store32(ctx.gpr[6], samples);  // muestras
    if (ctx.gpr[7] != 0u) rt.memory().store32(ctx.gpr[7], end);      // end flag
    if (ctx.gpr[8] != 0u) rt.memory().store32(ctx.gpr[8], remains);  // frames restantes
    set_ret(ctx, 0u);
    return 0;
}

std::uint32_t atrac_set_loop(Runtime &, AllegrexContext &ctx) {
    AtracState *state = atrac_at(ctx.gpr[4]);
    if (state == nullptr) { set_ret(ctx, kAtracErrNoId); return 0; }
    state->loop_count = static_cast<std::int32_t>(ctx.gpr[5]);
    if (state->decoded) {
        state->stream.set_loop_count(state->loop_count);
        if (!state->stream.info().has_loop && state->loop_count > 0) {
            set_ret(ctx, kAtracErrNoLoopInformation);
            return 0;
        }
    }
    set_ret(ctx, 0u);
    return 0;
}

std::uint32_t atrac_second_info(Runtime &rt, AllegrexContext &ctx) {
    AtracState *state = atrac_at(ctx.gpr[4]);
    if (state == nullptr) { set_ret(ctx, kAtracErrNoId); return 0; }
    if (ctx.gpr[5] != 0u) rt.memory().store32(ctx.gpr[5], 0u);
    if (ctx.gpr[6] != 0u) rt.memory().store32(ctx.gpr[6], 0u);
    set_ret(ctx, kAtracErrSecondBufferNotNeeded);
    return 0;
}

std::uint32_t atrac_set_second(Runtime &, AllegrexContext &ctx) {
    AtracState *state = atrac_at(ctx.gpr[4]);
    if (state == nullptr) { set_ret(ctx, kAtracErrNoId); return 0; }
    state->second_address = ctx.gpr[5];
    state->second_size = ctx.gpr[6];
    set_ret(ctx, 0u);
    return 0;
}

std::uint32_t atrac_internal_error(Runtime &rt, AllegrexContext &ctx) {
    AtracState *state = atrac_at(ctx.gpr[4]);
    if (state == nullptr) { set_ret(ctx, kAtracErrNoId); return 0; }
    if (ctx.gpr[5] != 0u) rt.memory().store32(ctx.gpr[5], 0u);
    set_ret(ctx, 0u);
    return 0;
}

}  // namespace

void pes6_audio_set_sink(Pes6AudioSink sink, void *user) noexcept {
    g_sink = sink;
    g_sink_user = user;
}

void pes6_install_audio_hle(Runtime &rt) {
    g_channels = {};
    g_sas.clear();
    g_atrac.clear();
    g_next_atrac_id = 1;
    g_frames_emitted = 0;

    // ---- sceAudio ---------------------------------------------------------
    rt.register_hle("sceAudio", 0x5EC81C55u, audio_ch_reserve);          // ChReserve
    rt.register_hle("sceAudio", 0x6FC46853u, audio_ch_release);          // ChRelease
    rt.register_hle("sceAudio", 0x136CAF51u, audio_output_blocking);     // OutputBlocking
    rt.register_hle("sceAudio", 0x8C1009B2u, audio_output);              // Output
    rt.register_hle("sceAudio", 0x13F592BCu, audio_output_panned_blocking);
    rt.register_hle("sceAudio", 0xE2D56B2Du, audio_output_panned);
    rt.register_hle("sceAudio", 0x95FD0C2Du, audio_change_config);
    rt.register_hle("sceAudio", 0xB011922Fu, audio_rest_length);
    rt.register_hle("sceAudio", 0xE9D97901u, audio_rest_length);
    rt.register_hle("sceAudio", 0xB7E1D8E7u, audio_change_volume);
    rt.register_hle("sceAudio", 0xCB2E439Eu, audio_set_data_len);

    // ---- sceSasCore -------------------------------------------------------
    rt.register_hle("sceSasCore", 0x42778A9Fu, sas_init);
    rt.register_hle("sceSasCore", 0xA3589D81u, sas_core);                  // __sceSasCore
    rt.register_hle("sceSasCore", 0x50A14DFCu, sas_core_with_mix);         // __sceSasCoreWithMix
    rt.register_hle("sceSasCore", 0x99944089u, sas_set_voice);
    rt.register_hle("sceSasCore", 0xAD84D37Fu, sas_set_pitch);
    rt.register_hle("sceSasCore", 0x440CA7D8u, sas_set_volume);
    rt.register_hle("sceSasCore", 0xB7660A23u, sas_set_noise);
    rt.register_hle("sceSasCore", 0x76F01ACAu, sas_set_key_on);
    rt.register_hle("sceSasCore", 0xA0CF2FA4u, sas_set_key_off);
    rt.register_hle("sceSasCore", 0x019B25EBu, sas_set_adsr);
    rt.register_hle("sceSasCore", 0x9EC3676Au, sas_set_adsr_mode);
    rt.register_hle("sceSasCore", 0xCBCD4F79u, sas_set_simple_adsr);
    rt.register_hle("sceSasCore", 0x5F9529F6u, sas_set_sl);
    rt.register_hle("sceSasCore", 0x74AE582Au, sas_get_envelope_height);
    rt.register_hle("sceSasCore", 0x68A46B95u, sas_get_end_flag);
    rt.register_hle("sceSasCore", 0x787D04D5u, sas_set_pause);
    rt.register_hle("sceSasCore", 0x2C8E6AB3u, sas_get_pause_flag);
    rt.register_hle("sceSasCore", 0x33D4AB37u, sas_rev_type);
    rt.register_hle("sceSasCore", 0x267A6DD2u, sas_rev_param);
    rt.register_hle("sceSasCore", 0xF983B186u, sas_rev_von);
    rt.register_hle("sceSasCore", 0xD5A229C9u, sas_rev_evol);

    // ---- sceAtrac3plus ----------------------------------------------------
    rt.register_hle("sceAtrac3plus", 0x7A20E7AFu, atrac_set_data);
    rt.register_hle("sceAtrac3plus", 0x61EB33F5u, atrac_release);
    rt.register_hle("sceAtrac3plus", 0x5D268707u, atrac_get_stream_info);
    rt.register_hle("sceAtrac3plus", 0x7DB31251u, atrac_add_stream);
    rt.register_hle("sceAtrac3plus", 0x9AE849A7u, atrac_get_remain_frame);
    rt.register_hle("sceAtrac3plus", 0x6A8C3CD5u, atrac_decode_data);
    rt.register_hle("sceAtrac3plus", 0x868120B5u, atrac_set_loop);
    rt.register_hle("sceAtrac3plus", 0x83E85EA0u, atrac_second_info);
    rt.register_hle("sceAtrac3plus", 0x83BF7AFDu, atrac_set_second);
    rt.register_hle("sceAtrac3plus", 0xE88F759Bu, atrac_internal_error);
}

}  // namespace psprecomp

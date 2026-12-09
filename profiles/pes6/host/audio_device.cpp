// Salida de audio a un dispositivo real.
//
// Android: AAudio en modo bloqueante, PCM s16 estereo a 44.100 Hz. El sink de
// hle_audio se llama desde el hilo del emulador; AAudioStream_write bloquea
// cuando la cola del dispositivo esta llena, asi que marca el ritmo real del
// juego sin un hilo adicional.
//
// Otras plataformas: no hay backend; se mantiene el volcado PES6_AUDIO_DUMP.
#include "audio_device.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>

#if defined(PES6_HAVE_AAUDIO)
#include <aaudio/AAudio.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <vector>

#include "hle_audio.hpp"

namespace {

constexpr std::uint32_t kSampleRate = 44100u;
// El emulador es cooperativo: si AAudio bloquea aqui, detiene TODOS los hilos
// del juego (se midieron slices de 20 s en el hilo de audio). Se escribe sin
// esperar; el ritmo lo marca el propio guest con sceAudioOutput*Blocking.
constexpr std::int64_t kWriteTimeoutNs = 0;
// Capacidad por defecto del stream (frames). Se puede cambiar con
// PES6_AUDIO_BUFFER=<frames> sin recompilar (256..16384).
constexpr std::uint32_t kDefaultBufferFrames = 4096u;

AAudioStream *g_stream = nullptr;
std::atomic<bool> g_failed{false};
std::atomic<bool> g_open{false};

// Diagnostico de la salida real: PES6_AUDIO_STATS=1 imprime cada 5 s cuantos
// frames llegan del guest, su pico/RMS y cuantos bloques descarta el sink.
// Sirve para separar "el juego no emite audio" de "AAudio no da espacio".
struct Stats {
    std::uint64_t frames = 0;  // frames entregados por el guest
    std::uint64_t peak = 0;    // pico absoluto (0..32768)
    std::uint64_t energy = 0;  // suma de cuadrados (para el RMS)
    std::uint64_t drops = 0;   // bloques descartados por falta de espacio
};

Stats g_stats;
std::uint64_t g_stats_next = 0;

bool stats_enabled() {
    static const bool enabled = std::getenv("PES6_AUDIO_STATS") != nullptr;
    return enabled;
}

void report_stats(const char *motivo, bool force) {
    if (!force && !stats_enabled()) return;
    if (g_stats.frames == 0u) return;
    const std::uint64_t samples = g_stats.frames * 2u;
    const double rms = std::sqrt(static_cast<double>(g_stats.energy) /
                                 static_cast<double>(samples));
    std::fprintf(stderr,
                 "[audio] %s: %llu frames (%.2f s), pico=%llu, rms=%.1f, "
                 "descartes=%llu\n",
                 motivo, static_cast<unsigned long long>(g_stats.frames),
                 static_cast<double>(g_stats.frames) / 44100.0,
                 static_cast<unsigned long long>(g_stats.peak), rms,
                 static_cast<unsigned long long>(g_stats.drops));
}

std::uint32_t env_u32(const char *name, std::uint32_t fallback) {
    const char *value = std::getenv(name);
    if (value == nullptr || *value == '\0') return fallback;
    char *end = nullptr;
    const unsigned long parsed = std::strtoul(value, &end, 0);
    if (end == value || parsed == 0) return fallback;
    return static_cast<std::uint32_t>(parsed);
}

// Resampler lineal por bloques para admitir dispositivos a 48 kHz. El estado
// sobrevive entre llamadas: prev/cur son muestras consecutivas y phase esta en
// [0,1). A 44,1 kHz el paso es 1.0.
std::int32_t g_stream_rate = 44100;
double g_phase = 0.0;
std::int16_t g_prev_l = 0, g_prev_r = 0;
std::int16_t g_cur_l = 0, g_cur_r = 0;
bool g_has_cur = false;
std::vector<std::int16_t> g_resample;

void log_once(const char *message, aaudio_result_t result) {
    std::fprintf(stderr, "[audio] AAudio: %s (%s)\n", message,
                 AAudio_convertResultToText(result));
}

void error_callback(AAudioStream *, void *, aaudio_result_t error) {
    if (error != AAUDIO_OK) {
        std::fprintf(stderr, "[audio] AAudio error %s; se desactiva la salida\n",
                     AAudio_convertResultToText(error));
        g_failed.store(true);
    }
}

void write_frames(const std::int16_t *frames, std::size_t frame_count) {
    const auto *cursor = frames;
    std::int64_t remaining = static_cast<std::int64_t>(frame_count);
    int zero_retries = 0;
    while (remaining > 0) {
        const auto chunk = static_cast<std::int32_t>(
            std::min<std::int64_t>(remaining, 1 << 20));
        const aaudio_result_t written =
            AAudioStream_write(g_stream, cursor, chunk, kWriteTimeoutNs);
        if (written < 0) {
            std::fprintf(stderr, "[audio] AAudio write: %s\n",
                         AAudio_convertResultToText(written));
            g_failed.store(true);
            return;
        }
        if (written == 0) {
            // El stream puede quedarse en STARTING en algunos dispositivos: se
            // reintenta arrancar y no se inunda el log con cada bloque.
            if (AAudioStream_getState(g_stream) != AAUDIO_STREAM_STATE_STARTED) {
                AAudioStream_requestStart(g_stream);
            }
            if (++zero_retries > 3) {
                static bool avisado = false;
                ++g_stats.drops;
                if (!avisado) {
                    std::fprintf(stderr,
                                 "[audio] AAudio sin espacio; se descartan bloques (aviso unico)\n");
                    avisado = true;
                }
                return;
            }
            continue;
        }
        zero_retries = 0;
        cursor += static_cast<std::size_t>(written) * 2u;
        remaining -= written;
    }
}

void device_sink(const std::int16_t *frames, std::size_t frame_count,
                 std::uint32_t, void *) {
    if (g_stream == nullptr || g_failed.load(std::memory_order_relaxed)) return;
    {
        // Contadores siempre activos (coste despreciable): el resumen de cierre
        // sale siempre y la traza periodica solo con PES6_AUDIO_STATS.
        std::uint64_t peak = 0;
        std::uint64_t energy = 0;
        const std::size_t samples = frame_count * 2u;
        for (std::size_t i = 0; i < samples; ++i) {
            const std::int64_t value = frames[i];
            const std::uint64_t magnitude =
                static_cast<std::uint64_t>(value < 0 ? -value : value);
            if (magnitude > peak) peak = magnitude;
            energy += static_cast<std::uint64_t>(value * value);
        }
        g_stats.frames += static_cast<std::uint64_t>(frame_count);
        if (peak > g_stats.peak) g_stats.peak = peak;
        g_stats.energy += energy;
        if (g_stats.frames >= g_stats_next) {
            report_stats("estadisticas", false);
            g_stats_next = g_stats.frames + 44100ull * 5ull;
        }
    }
    if (g_stream_rate == static_cast<std::int32_t>(kSampleRate)) {
        write_frames(frames, frame_count);
        return;
    }

    const double step = static_cast<double>(kSampleRate) /
                        static_cast<double>(g_stream_rate);
    g_resample.clear();
    g_resample.reserve(static_cast<std::size_t>(frame_count * step) + 4u);
    std::size_t index = 0;
    for (;;) {
        if (!g_has_cur) {
            if (index >= frame_count) break;
            g_cur_l = frames[index * 2u];
            g_cur_r = frames[index * 2u + 1u];
            ++index;
            g_has_cur = true;
        }
        const int left = static_cast<int>(std::lround(
            g_prev_l + (static_cast<double>(g_cur_l) - g_prev_l) * g_phase));
        const int right = static_cast<int>(std::lround(
            g_prev_r + (static_cast<double>(g_cur_r) - g_prev_r) * g_phase));
        g_resample.push_back(static_cast<std::int16_t>(std::clamp(left, -32768, 32767)));
        g_resample.push_back(static_cast<std::int16_t>(std::clamp(right, -32768, 32767)));

        g_phase += step;
        while (g_phase >= 1.0) {
            g_phase -= 1.0;
            g_prev_l = g_cur_l;
            g_prev_r = g_cur_r;
            if (index < frame_count) {
                g_cur_l = frames[index * 2u];
                g_cur_r = frames[index * 2u + 1u];
                ++index;
            } else {
                g_has_cur = false;
                break;
            }
        }
        if (!g_has_cur) break;
    }
    if (!g_resample.empty())
        write_frames(g_resample.data(), g_resample.size() / 2u);
}

}  // namespace

#endif

namespace psprecomp {

bool pes6_audio_open_device() {
#if !defined(PES6_HAVE_AAUDIO)
    return false;
#else
    if (g_open.load()) return true;
    if (std::getenv("PES6_AUDIO_DUMP") != nullptr) {
        std::fprintf(stderr, "[audio] PES6_AUDIO_DUMP definido: se usa el volcado, no el dispositivo\n");
        return false;
    }
    if (const char *device = std::getenv("PES6_AUDIO_DEVICE")) {
        if (device[0] == '0' && device[1] == '\0') {
            std::fprintf(stderr, "[audio] dispositivo desactivado por PES6_AUDIO_DEVICE=0\n");
            return false;
        }
    }

    AAudioStreamBuilder *builder = nullptr;
    aaudio_result_t result = AAudio_createStreamBuilder(&builder);
    if (result != AAUDIO_OK || builder == nullptr) {
        log_once("no se pudo crear el builder", result);
        return false;
    }
    const std::uint32_t buffer_frames =
        std::clamp(env_u32("PES6_AUDIO_BUFFER", kDefaultBufferFrames), 256u, 16384u);
    const bool low_latency = std::getenv("PES6_AUDIO_LOW_LATENCY") != nullptr;
    AAudioStreamBuilder_setDirection(builder, AAUDIO_DIRECTION_OUTPUT);
    AAudioStreamBuilder_setPerformanceMode(
        builder, low_latency ? AAUDIO_PERFORMANCE_MODE_LOW_LATENCY
                             : AAUDIO_PERFORMANCE_MODE_NONE);
    AAudioStreamBuilder_setSharingMode(builder, AAUDIO_SHARING_MODE_SHARED);
    AAudioStreamBuilder_setFormat(builder, AAUDIO_FORMAT_PCM_I16);
    AAudioStreamBuilder_setChannelCount(builder, 2);
    AAudioStreamBuilder_setSampleRate(builder, static_cast<std::int32_t>(kSampleRate));
    AAudioStreamBuilder_setBufferCapacityInFrames(builder,
                                                  static_cast<std::int32_t>(buffer_frames));
    AAudioStreamBuilder_setErrorCallback(builder, error_callback, nullptr);

    g_stream = nullptr;
    result = AAudioStreamBuilder_openStream(builder, &g_stream);
    AAudioStreamBuilder_delete(builder);
    if (result != AAUDIO_OK || g_stream == nullptr) {
        log_once("no se pudo abrir el stream de salida", result);
        if (g_stream != nullptr) {
            AAudioStream_close(g_stream);
            g_stream = nullptr;
        }
        return false;
    }

    const std::int32_t rate = AAudioStream_getSampleRate(g_stream);
    const std::int32_t channels = AAudioStream_getChannelCount(g_stream);
    if (rate < 8000 || channels != 2) {
        std::fprintf(stderr,
                     "[audio] AAudio devolvio %d Hz / %d canales; se necesitan 2 canales\n",
                     rate, channels);
        AAudioStream_close(g_stream);
        g_stream = nullptr;
        return false;
    }
    g_stream_rate = rate;
    // El tamano de buffer solo se puede fijar en el stream ya abierto (el
    // builder no tiene setBufferSizeInFrames en NDK 26/27). Un buffer grande
    // evita que el motor de audio se quede sin espacio en el moto g.
    (void)AAudioStream_setBufferSizeInFrames(g_stream,
                                             static_cast<std::int32_t>(buffer_frames));

    result = AAudioStream_requestStart(g_stream);
    if (result != AAUDIO_OK) {
        log_once("no se pudo arrancar el stream", result);
        AAudioStream_close(g_stream);
        g_stream = nullptr;
        return false;
    }
    aaudio_stream_state_t state = AAudioStream_getState(g_stream);
    for (int attempt = 0; attempt < 50 && state == AAUDIO_STREAM_STATE_STARTING; ++attempt) {
        aaudio_stream_state_t next = state;
        result = AAudioStream_waitForStateChange(g_stream, state, &next, 100000000LL);
        if (result != AAUDIO_OK) break;
        state = next;
    }
    if (state == AAUDIO_STREAM_STATE_STARTING) {
        // Algunos dispositivos (moto g) tardan mas de 5 s en pasar a STARTED;
        // requestStart ya fue aceptado, asi que se conserva el stream.
        std::fprintf(stderr, "[audio] AAudio sigue en STARTING; se conserva el stream\n");
    } else if (state != AAUDIO_STREAM_STATE_STARTED) {
        std::fprintf(stderr, "[audio] AAudio no arranco (estado %d)\n",
                     static_cast<int>(state));
        AAudioStream_close(g_stream);
        g_stream = nullptr;
        return false;
    }

    g_failed.store(false);
    g_open.store(true);
    g_phase = 0.0;
    g_has_cur = false;
    g_prev_l = g_prev_r = 0;
    g_stats = Stats{};
    g_stats_next = 44100ull * 5ull;
    pes6_audio_set_sink(device_sink, nullptr);
    std::fprintf(stderr,
                 "[audio] dispositivo AAudio abierto: %d Hz, 2 canales, s16, "
                 "%s, buffer %u frames%s\n",
                 g_stream_rate, low_latency ? "low-latency" : "estandar",
                 buffer_frames,
                 g_stream_rate == static_cast<std::int32_t>(kSampleRate) ? ""
                                                                        : " (resample 44,1k)");
    return true;
#endif
}

void pes6_audio_close_device() {
#if defined(PES6_HAVE_AAUDIO)
    if (!g_open.exchange(false)) return;
    pes6_audio_set_sink(nullptr, nullptr);
    report_stats("resumen del dispositivo", true);
    if (g_stream != nullptr) {
        AAudioStream_requestStop(g_stream);
        AAudioStream_close(g_stream);
        g_stream = nullptr;
    }
    g_failed.store(false);
    std::fprintf(stderr, "[audio] dispositivo AAudio cerrado\n");
#endif
}

}  // namespace psprecomp

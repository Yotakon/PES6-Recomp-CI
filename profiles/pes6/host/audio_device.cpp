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

AAudioStream *g_stream = nullptr;
std::atomic<bool> g_failed{false};
std::atomic<bool> g_open{false};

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
    AAudioStreamBuilder_setDirection(builder, AAUDIO_DIRECTION_OUTPUT);
    AAudioStreamBuilder_setPerformanceMode(builder, AAUDIO_PERFORMANCE_MODE_NONE);
    AAudioStreamBuilder_setSharingMode(builder, AAUDIO_SHARING_MODE_SHARED);
    AAudioStreamBuilder_setFormat(builder, AAUDIO_FORMAT_PCM_I16);
    AAudioStreamBuilder_setChannelCount(builder, 2);
    AAudioStreamBuilder_setSampleRate(builder, static_cast<std::int32_t>(kSampleRate));
    AAudioStreamBuilder_setBufferCapacityInFrames(builder, 4096);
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
    (void)AAudioStream_setBufferSizeInFrames(g_stream, 4096);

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
    pes6_audio_set_sink(device_sink, nullptr);
    std::fprintf(stderr,
                 "[audio] dispositivo AAudio abierto: %d Hz, 2 canales, s16, estandar%s\n",
                 g_stream_rate,
                 g_stream_rate == static_cast<std::int32_t>(kSampleRate) ? "" : " (resample 44,1k)");
    return true;
#endif
}

void pes6_audio_close_device() {
#if defined(PES6_HAVE_AAUDIO)
    if (!g_open.exchange(false)) return;
    pes6_audio_set_sink(nullptr, nullptr);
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

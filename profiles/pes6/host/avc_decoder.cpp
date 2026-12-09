#include "avc_decoder.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>

#include "pmf_demux.hpp"

#ifdef __ANDROID__
#include <android/native_window.h>
#include <media/NdkImage.h>
#include <media/NdkImageReader.h>
#include <media/NdkMediaCodec.h>
#include <media/NdkMediaFormat.h>
#define PES6_HAVE_MEDIACODEC 1
#endif

namespace psprecomp {

struct AvcStreamDecoder::Impl {
    PmfVideo video;
    bool loaded = false;

    std::mutex mutex;
    std::condition_variable cv;
    std::deque<AvcFrame> queue;
    bool eos = false;       // el hilo termino de producir
    bool failed = false;
    std::atomic<bool> stop_flag{false};
    std::thread worker;

    static constexpr std::size_t kMaxQueue = 6;

    void push(AvcFrame &&f) {
        std::unique_lock<std::mutex> lock(mutex);
        cv.wait(lock, [&] { return queue.size() < kMaxQueue || stop_flag.load(); });
        if (stop_flag.load()) return;
        queue.push_back(std::move(f));
        cv.notify_all();
    }

    void finish(bool fail) {
        std::lock_guard<std::mutex> lock(mutex);
        eos = true;
        failed = failed || fail;
        cv.notify_all();
    }

    bool queue_has_room() {
        std::lock_guard<std::mutex> lock(mutex);
        return queue.size() < kMaxQueue;
    }

    void join() {
        {
            std::lock_guard<std::mutex> lock(mutex);
            stop_flag = true;
        }
        cv.notify_all();
        if (worker.joinable()) worker.join();
    }

#ifdef PES6_HAVE_MEDIACODEC
    static std::uint8_t clamp8(int v) {
        return static_cast<std::uint8_t>(v < 0 ? 0 : (v > 255 ? 255 : v));
    }

    // YUV_420_888 -> RGBA, BT.601 rango completo (el PMF es yuvj420p).
    static bool convert(AImage *img, AvcFrame &out) {
        std::int32_t w = 0, h = 0;
        AImage_getWidth(img, &w);
        AImage_getHeight(img, &h);
        if (w <= 0 || h <= 0) return false;
        std::uint8_t *planes[3] = {nullptr, nullptr, nullptr};
        std::int32_t lens[3] = {0, 0, 0}, rowstride[3] = {0, 0, 0}, pixstride[3] = {0, 0, 0};
        for (int p = 0; p < 3; ++p) {
            if (AImage_getPlaneData(img, p, &planes[p], &lens[p]) != AMEDIA_OK ||
                AImage_getPlaneRowStride(img, p, &rowstride[p]) != AMEDIA_OK ||
                AImage_getPlanePixelStride(img, p, &pixstride[p]) != AMEDIA_OK ||
                !planes[p]) {
                return false;
            }
        }
        out.width = static_cast<std::uint32_t>(w);
        out.height = static_cast<std::uint32_t>(h);
        out.rgba.resize(static_cast<std::size_t>(w) * h * 4u);
        for (int y = 0; y < h; ++y) {
            const std::uint8_t *yrow = planes[0] + std::size_t(y) * rowstride[0];
            const std::uint8_t *urow = planes[1] + std::size_t(y / 2) * rowstride[1];
            const std::uint8_t *vrow = planes[2] + std::size_t(y / 2) * rowstride[2];
            std::uint8_t *dst = out.rgba.data() + std::size_t(y) * w * 4u;
            for (int x = 0; x < w; ++x) {
                const int Y = yrow[std::size_t(x) * pixstride[0]];
                const int U = urow[std::size_t(x / 2) * pixstride[1]] - 128;
                const int V = vrow[std::size_t(x / 2) * pixstride[2]] - 128;
                dst[0] = clamp8(Y + ((359 * V) >> 8));
                dst[1] = clamp8(Y - ((88 * U + 183 * V) >> 8));
                dst[2] = clamp8(Y + ((454 * U) >> 8));
                // El hardware deja el alfa a 0 en el buffer de sceMpegAvcDecode
                // (PPSSPP: writeVideoLineRGBA enmascara 0x00FFFFFF).
                dst[3] = 0;
                dst += 4;
            }
        }
        return true;
    }

    // Salida ByteBuffer: el codec entrega YUV 4:2:0 con su propio stride,
    // slice-height y crop. Se soportan los dos layouts que usan los decoders
    // de Android: planar (color-format 19) y semiplanar NV12 (21 y variantes
    // Qualcomm, con el plano UV intercalado).
    struct RawLayout {
        int color = -1;
        int stride = 0;
        int slice = 0;
        int left = 0, top = 0, right = 0, bottom = 0;
    };

    static RawLayout raw_layout(AMediaFormat *f, std::uint32_t w, std::uint32_t h) {
        RawLayout l;
        l.stride = static_cast<int>(w);
        l.slice = static_cast<int>(h);
        l.right = static_cast<int>(w) - 1;
        l.bottom = static_cast<int>(h) - 1;
        AMediaFormat_getInt32(f, "color-format", &l.color);
        AMediaFormat_getInt32(f, "stride", &l.stride);
        AMediaFormat_getInt32(f, "slice-height", &l.slice);
        AMediaFormat_getInt32(f, "crop-left", &l.left);
        AMediaFormat_getInt32(f, "crop-top", &l.top);
        AMediaFormat_getInt32(f, "crop-right", &l.right);
        AMediaFormat_getInt32(f, "crop-bottom", &l.bottom);
        return l;
    }

    static bool convert_raw(const RawLayout &l, const std::uint8_t *data, std::size_t size,
                            AvcFrame &out) {
        const int w = l.right - l.left + 1;
        const int h = l.bottom - l.top + 1;
        if (w <= 0 || h <= 0 || l.stride <= 0 || l.slice <= 0) return false;
        const std::size_t y_size = std::size_t(l.stride) * std::size_t(l.slice);
        if (size < y_size + y_size / 2u) return false;
        const bool planar = l.color == 19;  // COLOR_FormatYUV420Planar
        const std::uint8_t *y_plane = data;
        const std::uint8_t *u_plane = data + y_size;
        const std::uint8_t *v_plane =
            planar ? u_plane + (std::size_t(l.stride) / 2u) * (std::size_t(l.slice) / 2u)
                   : u_plane + 1;
        const int cstride = planar ? l.stride / 2 : l.stride;
        const int cstep = planar ? 1 : 2;
        out.width = static_cast<std::uint32_t>(w);
        out.height = static_cast<std::uint32_t>(h);
        out.rgba.resize(std::size_t(w) * h * 4u);
        for (int y = 0; y < h; ++y) {
            const std::uint8_t *yrow = y_plane + std::size_t(y + l.top) * l.stride;
            const std::uint8_t *urow = u_plane + std::size_t((y + l.top) / 2) * cstride;
            const std::uint8_t *vrow = v_plane + std::size_t((y + l.top) / 2) * cstride;
            std::uint8_t *dst = out.rgba.data() + std::size_t(y) * w * 4u;
            for (int x = 0; x < w; ++x) {
                const int yy = yrow[x + l.left];
                const int uu = urow[((x + l.left) / 2) * cstep] - 128;
                const int vv = vrow[((x + l.left) / 2) * cstep] - 128;
                dst[0] = clamp8(yy + ((359 * vv) >> 8));
                dst[1] = clamp8(yy - ((88 * uu + 183 * vv) >> 8));
                dst[2] = clamp8(yy + ((454 * uu) >> 8));
                dst[3] = 0;
                dst += 4;
            }
        }
        return true;
    }

    // Recoge las imagenes que el codec ya haya renderizado en el reader.
    // `wait_ms` es lo que se espera a la primera; despues se vacia sin esperar.
    void drain_images(AImageReader *reader, int wait_ms) {
        auto deadline =
            std::chrono::steady_clock::now() + std::chrono::milliseconds(wait_ms);
        for (;;) {
            AImage *img = nullptr;
            const media_status_t st = AImageReader_acquireNextImage(reader, &img);
            if (st == AMEDIA_OK && img) {
                AvcFrame f;
                if (convert(img, f)) push(std::move(f));
                AImage_delete(img);
                // Ya hay imagen: el resto solo se vacia sin esperar.
                deadline = std::chrono::steady_clock::now();
                continue;
            }
            if (std::chrono::steady_clock::now() >= deadline || stop_flag.load()) return;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }

    void run_surface() {
        AImageReader *reader = nullptr;
        ANativeWindow *window = nullptr;
        AMediaCodec *codec = nullptr;
        AMediaFormat *fmt = nullptr;
        bool started = false;
        const auto cleanup = [&]() {
            if (codec) {
                if (started) AMediaCodec_stop(codec);
                AMediaCodec_delete(codec);
            }
            if (fmt) AMediaFormat_delete(fmt);
            if (reader) AImageReader_delete(reader);
        };

        if (AImageReader_new(static_cast<std::int32_t>(video.width),
                             static_cast<std::int32_t>(video.height),
                             AIMAGE_FORMAT_YUV_420_888, 8, &reader) != AMEDIA_OK ||
            AImageReader_getWindow(reader, &window) != AMEDIA_OK) {
            std::fprintf(stderr, "[mpeg] AImageReader no disponible\n");
            cleanup();
            finish(true);
            return;
        }
        codec = AMediaCodec_createDecoderByType("video/avc");
        fmt = AMediaFormat_new();
        if (!codec || !fmt) {
            std::fprintf(stderr, "[mpeg] sin decoder video/avc\n");
            cleanup();
            finish(true);
            return;
        }
        AMediaFormat_setString(fmt, "mime", "video/avc");
        AMediaFormat_setInt32(fmt, "width", static_cast<std::int32_t>(video.width));
        AMediaFormat_setInt32(fmt, "height", static_cast<std::int32_t>(video.height));
        if (!video.sps.empty()) AMediaFormat_setBuffer(fmt, "csd-0", video.sps.data(), video.sps.size());
        if (!video.pps.empty()) AMediaFormat_setBuffer(fmt, "csd-1", video.pps.data(), video.pps.size());
        if (AMediaCodec_configure(codec, fmt, window, nullptr, 0) != AMEDIA_OK ||
            AMediaCodec_start(codec) != AMEDIA_OK) {
            std::fprintf(stderr, "[mpeg] no se pudo configurar/iniciar MediaCodec\n");
            cleanup();
            finish(true);
            return;
        }
        started = true;
        std::fprintf(stderr, "[mpeg] MediaCodec avc %ux%u, %zu AU\n", video.width,
                     video.height, video.aus.size());

        std::size_t next_au = 0;
        bool input_eos = false;
        bool output_eos = false;
        while (!stop_flag.load() && !output_eos) {
            if (!queue_has_room()) {
                std::unique_lock<std::mutex> lock(mutex);
                cv.wait_for(lock, std::chrono::milliseconds(20), [&] {
                    return queue.size() < kMaxQueue || stop_flag.load();
                });
                continue;
            }
            if (!input_eos) {
                const ssize_t in = AMediaCodec_dequeueInputBuffer(codec, 2000);
                if (in >= 0) {
                    std::size_t cap = 0;
                    std::uint8_t *buf = AMediaCodec_getInputBuffer(codec, static_cast<size_t>(in), &cap);
                    if (next_au < video.aus.size() && buf) {
                        const PmfAu &au = video.aus[next_au];
                        const std::size_t n = std::min(au.size, cap);
                        std::memcpy(buf, video.es.data() + au.offset, n);
                        const std::uint64_t pts_us =
                            static_cast<std::uint64_t>(std::max<std::int64_t>(au.pts, 0)) * 1000000ull / 90000ull;
                        AMediaCodec_queueInputBuffer(codec, static_cast<size_t>(in), 0, n, pts_us, 0);
                        ++next_au;
                    } else {
                        AMediaCodec_queueInputBuffer(codec, static_cast<size_t>(in), 0, 0, 0,
                                                     AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM);
                        input_eos = true;
                    }
                }
            }
            AMediaCodecBufferInfo info;
            const ssize_t out = AMediaCodec_dequeueOutputBuffer(codec, &info, 2000);
            if (out >= 0) {
                const bool last = (info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) != 0;
                const bool render = info.size > 0;
                AMediaCodec_releaseOutputBuffer(codec, static_cast<size_t>(out), render);
                if (render) drain_images(reader, 30);
                if (last) output_eos = true;
            }
        }
        if (!stop_flag.load()) drain_images(reader, 100);
        cleanup();
        finish(false);
    }
    // Salida por ByteBuffer (por defecto): sin ANativeWindow/ImageReader, no
    // necesita gralloc y por tanto tambien funciona en Termux/host. El codec
    // entrega YUV 4:2:0 y AMediaCodec_getOutputImage da los planos reales con
    // su stride y slice-height, asi que se reutiliza `convert()`.
    // PES6_AVC_SURFACE=1 fuerza la ruta antigua con ImageReader.
    void run_bytebuffer() {
        AMediaCodec *codec = AMediaCodec_createDecoderByType("video/avc");
        AMediaFormat *fmt = AMediaFormat_new();
        const auto cleanup = [&]() {
            if (codec) AMediaCodec_delete(codec);
            if (fmt) AMediaFormat_delete(fmt);
        };
        if (!codec || !fmt) {
            std::fprintf(stderr, "[mpeg] sin decoder video/avc\n");
            cleanup();
            finish(true);
            return;
        }
        AMediaFormat_setString(fmt, "mime", "video/avc");
        AMediaFormat_setInt32(fmt, "width", static_cast<std::int32_t>(video.width));
        AMediaFormat_setInt32(fmt, "height", static_cast<std::int32_t>(video.height));
        if (!video.sps.empty()) AMediaFormat_setBuffer(fmt, "csd-0", video.sps.data(), video.sps.size());
        if (!video.pps.empty()) AMediaFormat_setBuffer(fmt, "csd-1", video.pps.data(), video.pps.size());
        if (AMediaCodec_configure(codec, fmt, nullptr, nullptr, 0) != AMEDIA_OK ||
            AMediaCodec_start(codec) != AMEDIA_OK) {
            std::fprintf(stderr, "[mpeg] no se pudo configurar/iniciar MediaCodec (bytebuffer)\n");
            cleanup();
            finish(true);
            return;
        }
        std::fprintf(stderr, "[mpeg] MediaCodec avc %ux%u bytebuffer, %zu AU\n", video.width,
                     video.height, video.aus.size());

        std::size_t next_au = 0;
        bool input_eos = false;
        bool output_eos = false;
        int image_fail = 0;
        RawLayout layout;
        bool have_layout = false;
        while (!stop_flag.load() && !output_eos) {
            if (!queue_has_room()) {
                std::unique_lock<std::mutex> lock(mutex);
                cv.wait_for(lock, std::chrono::milliseconds(20), [&] {
                    return queue.size() < kMaxQueue || stop_flag.load();
                });
                continue;
            }
            if (!input_eos) {
                const ssize_t in = AMediaCodec_dequeueInputBuffer(codec, 2000);
                if (in >= 0) {
                    std::size_t cap = 0;
                    std::uint8_t *buf = AMediaCodec_getInputBuffer(codec, static_cast<size_t>(in), &cap);
                    if (next_au < video.aus.size() && buf) {
                        const PmfAu &au = video.aus[next_au];
                        const std::size_t n = std::min(au.size, cap);
                        std::memcpy(buf, video.es.data() + au.offset, n);
                        const std::uint64_t pts_us =
                            static_cast<std::uint64_t>(std::max<std::int64_t>(au.pts, 0)) * 1000000ull / 90000ull;
                        AMediaCodec_queueInputBuffer(codec, static_cast<size_t>(in), 0, n, pts_us, 0);
                        ++next_au;
                    } else {
                        AMediaCodec_queueInputBuffer(codec, static_cast<size_t>(in), 0, 0, 0,
                                                     AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM);
                        input_eos = true;
                    }
                }
            }
            AMediaCodecBufferInfo info{};
            const ssize_t out = AMediaCodec_dequeueOutputBuffer(codec, &info, 2000);
            if (out >= 0) {
                const bool last = (info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) != 0;
                if (info.size > 0) {
                    // NDK: getOutputBuffer devuelve el puntero al buffer y el
                    // tamano valido es el de AMediaCodecBufferInfo (hasta API
                    // 35 el out_size no es fiable). `info.offset` marca donde
                    // empieza el YUV.
                    std::size_t size = 0;
                    const std::uint8_t *data =
                        AMediaCodec_getOutputBuffer(codec, static_cast<size_t>(out), &size);
                    const std::size_t avail = static_cast<std::size_t>(info.size);
                    AvcFrame f;
                    if (data != nullptr && have_layout &&
                        convert_raw(layout, data + static_cast<std::size_t>(info.offset), avail, f)) {
                        push(std::move(f));
                    } else if (image_fail++ < 3) {
                        std::fprintf(stderr,
                                     "[mpeg] buffer de salida no convertible (color=%d stride=%d "
                                     "slice=%d size=%zu layout=%d)\n",
                                     layout.color, layout.stride, layout.slice, size,
                                     int(have_layout));
                    }
                }
                AMediaCodec_releaseOutputBuffer(codec, static_cast<size_t>(out), false);
                if (last) output_eos = true;
            } else if (out == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
                AMediaFormat *ofmt = AMediaCodec_getOutputFormat(codec);
                if (ofmt != nullptr) {
                    layout = raw_layout(ofmt, video.width, video.height);
                    have_layout = true;
                    std::fprintf(stderr,
                                 "[mpeg] salida YUV color=%d stride=%d slice=%d crop=%d,%d-%d,%d\n",
                                 layout.color, layout.stride, layout.slice, layout.left,
                                 layout.top, layout.right, layout.bottom);
                }
            }
        }
        cleanup();
        finish(false);
    }

    void run() {
        const char *surface = std::getenv("PES6_AVC_SURFACE");
        if (surface != nullptr && surface[0] != '\0' && surface[0] != '0') {
            run_surface();
        } else {
            run_bytebuffer();
        }
    }

#endif  // PES6_HAVE_MEDIACODEC
};

AvcStreamDecoder::AvcStreamDecoder() : impl_(new Impl) {}

AvcStreamDecoder::~AvcStreamDecoder() { stop(); }

void AvcStreamDecoder::stop() {
    impl_->join();
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->queue.clear();
}

bool AvcStreamDecoder::start(const std::string &pmf_path) {
#ifdef PES6_HAVE_MEDIACODEC
    stop();
    std::string error;
    if (!pmf_demux_file(pmf_path, impl_->video, error)) {
        std::fprintf(stderr, "[mpeg] %s: %s\n", pmf_path.c_str(), error.c_str());
        impl_->loaded = false;
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        impl_->queue.clear();
        impl_->eos = false;
        impl_->failed = false;
    }
    impl_->stop_flag = false;
    impl_->loaded = true;
    impl_->worker = std::thread([this] { impl_->run(); });
    return true;
#else
    (void)pmf_path;
    return false;
#endif
}

bool AvcStreamDecoder::pop_frame(AvcFrame &out, int timeout_ms) {
    std::unique_lock<std::mutex> lock(impl_->mutex);
    impl_->cv.wait_for(lock, std::chrono::milliseconds(timeout_ms), [&] {
        return !impl_->queue.empty() || impl_->eos;
    });
    if (impl_->queue.empty()) return false;
    out = std::move(impl_->queue.front());
    impl_->queue.pop_front();
    impl_->cv.notify_all();
    return true;
}

bool AvcStreamDecoder::active() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->loaded && !impl_->failed;
}

bool AvcStreamDecoder::finished() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->loaded && impl_->eos && impl_->queue.empty();
}

std::uint32_t AvcStreamDecoder::width() const { return impl_->video.width; }
std::uint32_t AvcStreamDecoder::height() const { return impl_->video.height; }
std::size_t AvcStreamDecoder::au_count() const { return impl_->video.aus.size(); }

bool AvcStreamDecoder::au_times(std::size_t n, std::int64_t &pts, std::int64_t &dts) const {
    if (n >= impl_->video.aus.size()) return false;
    pts = impl_->video.aus[n].pts;
    dts = impl_->video.aus[n].dts;
    return true;
}

}  // namespace psprecomp

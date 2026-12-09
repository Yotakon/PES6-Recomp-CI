// Implementacion del wrapper ATRAC3+ (ver atrac_decoder.hpp).
#include "atrac_decoder.hpp"

#include <algorithm>
#include <cstring>
#include <new>

#include "../../../third_party/at3_standalone/at3_decoders.h"

namespace psprecomp::atrac {
namespace {

// GUID de Sony para ATRAC3+ dentro de WAVE_FORMAT_EXTENSIBLE
// (KSDATAFORMAT_SUBTYPE_ATRAC3PLUS). Va en `fmt` a partir del byte 24.
constexpr std::uint8_t kAtrac3PlusGuid[16] = {
    0xBF, 0xAA, 0x23, 0xE9, 0x58, 0xCB, 0x71, 0x44,
    0xA1, 0x19, 0xFF, 0xFA, 0x01, 0xE4, 0xCE, 0x62,
};

// Muestras que el hardware descarta al principio de un ATRAC3+ (PPSSPP:
// Track::FirstOffsetExtra / SceAtracIdInfo::SkipSamples).
constexpr std::int32_t kCodecDelay = 0x170;

constexpr std::uint32_t kFormatExtensible = 0xFFFE;
constexpr std::uint32_t kFormatAtrac3 = 0x0270;
constexpr std::int32_t kCodecDelayAtrac3 = 0x45;

std::uint16_t read16(const std::uint8_t *p) {
    std::uint16_t value;
    std::memcpy(&value, p, sizeof(value));
    return value;
}

std::uint32_t read32(const std::uint8_t *p) {
    std::uint32_t value;
    std::memcpy(&value, p, sizeof(value));
    return value;
}

bool chunk_is(const std::uint8_t *p, const char *id) {
    return std::memcmp(p, id, 4) == 0;
}

// Convierte la salida planar float del decoder (-1..1) a s16, igual que
// PPSSPP (Core/HW/Atrac3Standalone.cpp).
std::int16_t clamp16(float value) {
    if (value >= 1.0f) return 32767;
    if (value <= -1.0f) return -32767;
    return static_cast<std::int16_t>(value * 32767.0f);
}

}  // namespace

bool parse_stream(const std::uint8_t *data, std::size_t size, StreamInfo &info) {
    info = StreamInfo{};
    if (data == nullptr || size < 12u) return false;
    if (!chunk_is(data, "RIFF") || !chunk_is(data + 8, "WAVE")) return false;

    const std::uint32_t declared = read32(data + 4);
    if (declared <= 0x7FFFFFFFu) info.riff_size = declared + 8u;

    bool have_fmt = false;
    bool have_data = false;
    bool fact_present = false;
    bool fact_extended = false;
    std::uint32_t fact_samples = 0;
    std::int32_t fact_first = 0;
    bool smpl_has_loop = false;
    std::uint32_t smpl_start = 0;
    std::uint32_t smpl_end = 0;

    std::size_t offset = 12u;
    while (offset + 8u <= size) {
        const std::uint8_t *header = data + offset;
        std::uint32_t chunk_size = read32(header + 4);
        const std::size_t body = offset + 8u;
        if (chunk_size > size - body) {
            // El chunk `data` puede venir truncado (streaming o buffer corto);
            // el resto de chunks deben estar completos para poder fiarse.
            if (!chunk_is(header, "data")) break;
            chunk_size = static_cast<std::uint32_t>(size - body);
        }
        const std::uint8_t *body_ptr = data + body;

        if (chunk_is(header, "fmt ")) {
            if (chunk_size < 16u) return false;
            const std::uint32_t format_tag = read16(body_ptr);
            const std::uint16_t channels = read16(body_ptr + 2);
            const std::uint32_t sample_rate = read32(body_ptr + 4);
            const std::uint16_t block_align = read16(body_ptr + 12);
            if (channels != 1u && channels != 2u) return false;
            if (sample_rate != kSampleRate) return false;
            if (block_align == 0u || block_align > 2048u) return false;
            if (format_tag == kFormatExtensible) {
                // El GUID solo esta si el chunk es WAVEFORMATEXTENSIBLE completo.
                if (chunk_size < 40u ||
                    std::memcmp(body_ptr + 24, kAtrac3PlusGuid, sizeof(kAtrac3PlusGuid)) != 0) {
                    return false;
                }
                info.plus = true;
                info.frames_per_block = static_cast<std::uint32_t>(kFramesPerBlock);
                info.codec_delay = kCodecDelay;
            } else if (format_tag == kFormatAtrac3) {
                // ATRAC3: fmt de 32 B (18 + cbSize=14 de extradata).
                if (chunk_size < 18u) return false;
                const std::uint16_t cb = read16(body_ptr + 16);
                if (cb > sizeof(info.extra) || chunk_size < 18u + cb) return false;
                info.plus = false;
                info.frames_per_block = 1024u;
                info.codec_delay = kCodecDelayAtrac3;
                info.extra_size = cb;
                std::memcpy(info.extra, body_ptr + 18, cb);
            } else {
                return false;
            }
            info.channels = channels;
            info.sample_rate = sample_rate;
            info.block_align = block_align;
            have_fmt = true;
        } else if (chunk_is(header, "fact")) {
            if (chunk_size < 4u) return false;
            fact_present = true;
            fact_samples = read32(body_ptr);
            if (chunk_size == 8u) {
                fact_first = static_cast<std::int32_t>(read32(body_ptr + 4));
            } else if (chunk_size >= 12u) {
                // FACT extendido: el retardo real esta en el tercer dword y los
                // puntos de loop se desplazan 0xb8 (comportamiento de PPSSPP).
                fact_first = static_cast<std::int32_t>(read32(body_ptr + 8));
                fact_extended = true;
            }
        } else if (chunk_is(header, "smpl")) {
            if (chunk_size < 36u) return false;
            const std::uint32_t loops = read32(body_ptr + 28);
            if (loops != 0u) {
                if (chunk_size < 52u) return false;
                const std::uint32_t start = read32(body_ptr + 44);
                const std::uint32_t end = read32(body_ptr + 48);
                if (end > start) {
                    smpl_has_loop = true;
                    smpl_start = start;
                    smpl_end = end;
                }
            }
        } else if (chunk_is(header, "data")) {
            info.data_offset = static_cast<std::uint32_t>(body);
            info.data_size = chunk_size;
            have_data = true;
            break;  // `data` es el ultimo chunk del RIFF de PES 6.
        }

        const std::uint64_t next = static_cast<std::uint64_t>(body) + chunk_size +
                                   (chunk_size & 1u);
        if (next > size) break;
        offset = static_cast<std::size_t>(next);
    }

    if (!have_fmt || !have_data) return false;

    info.total_blocks = info.data_size / info.block_align;
    if (info.total_blocks == 0u) return false;

    // PPSSPP: firstValidSample = 0x170 + fact[1].
    info.first_sample_offset = fact_first;
    info.first_valid_sample = info.codec_delay + fact_first;
    if (info.first_valid_sample < 0) info.first_valid_sample = 0;

    if (fact_extended && smpl_has_loop) {
        if (smpl_start >= 0xb8u) smpl_start -= 0xb8u;
        if (smpl_end >= 0xb8u) smpl_end -= 0xb8u;
    }

    // Limite decodificable: bloques presentes x 2048 muestras.
    const std::int64_t decoded_samples =
        static_cast<std::int64_t>(info.total_blocks) * static_cast<std::int64_t>(info.frames_per_block);
    std::int64_t valid_end;
    if (fact_present && fact_samples > 0u) {
        valid_end = static_cast<std::int64_t>(info.first_valid_sample) +
                    static_cast<std::int64_t>(fact_samples);
    } else {
        valid_end = decoded_samples;
    }
    if (valid_end > decoded_samples) valid_end = decoded_samples;
    if (valid_end < info.first_valid_sample) valid_end = info.first_valid_sample;
    info.total_samples = static_cast<std::uint32_t>(valid_end - info.first_valid_sample);

    if (smpl_has_loop) {
        const std::uint32_t loop_start =
            static_cast<std::uint32_t>(static_cast<std::int64_t>(smpl_start) + info.codec_delay);
        const std::uint32_t loop_end =
            static_cast<std::uint32_t>(static_cast<std::int64_t>(smpl_end) + info.codec_delay);
        if (loop_start < loop_end && loop_end <= static_cast<std::uint32_t>(valid_end)) {
            info.has_loop = true;
            info.loop_start = loop_start;
            info.loop_end = loop_end;
        }
    }

    return true;
}

Stream::~Stream() { close(); }

Stream::Stream(Stream &&other) noexcept
    : decoder_(other.decoder_),
      decoder3_(other.decoder3_),
      info_(other.info_),
      decode_pos_(other.decode_pos_),
      valid_end_(other.valid_end_),
      block_cursor_(other.block_cursor_),
      skip_frames_(other.skip_frames_),
      loop_count_(other.loop_count_),
      block_frames_(other.block_frames_) {
    planes_[0] = other.planes_[0];
    planes_[1] = other.planes_[1];
    block_pcm_ = other.block_pcm_;
    other.decoder_ = nullptr;
    other.planes_[0] = nullptr;
    other.planes_[1] = nullptr;
    other.block_pcm_ = nullptr;
    other.block_frames_ = 0;
}

Stream &Stream::operator=(Stream &&other) noexcept {
    if (this == &other) return *this;
    close();
    decoder_ = other.decoder_;
    decoder3_ = other.decoder3_;
    info_ = other.info_;
    decode_pos_ = other.decode_pos_;
    valid_end_ = other.valid_end_;
    block_cursor_ = other.block_cursor_;
    skip_frames_ = other.skip_frames_;
    loop_count_ = other.loop_count_;
    block_frames_ = other.block_frames_;
    planes_[0] = other.planes_[0];
    planes_[1] = other.planes_[1];
    block_pcm_ = other.block_pcm_;
    other.decoder_ = nullptr;
    other.decoder3_ = nullptr;
    other.planes_[0] = nullptr;
    other.planes_[1] = nullptr;
    other.block_pcm_ = nullptr;
    other.block_frames_ = 0;
    return *this;
}

bool Stream::open(const std::uint8_t *riff, std::size_t riff_size) {
    close();
    if (!parse_stream(riff, riff_size, info_)) return false;

    int block_align = info_.block_align;
    if (info_.plus) {
        decoder_ = atrac3p_alloc(info_.channels, &block_align);
        if (decoder_ == nullptr) return false;
    } else {
        decoder3_ = atrac3_alloc(info_.channels, &block_align, info_.extra, info_.extra_size);
        if (decoder3_ == nullptr) return false;
    }

    planes_[0] = new (std::nothrow) float[kFramesPerBlock];
    planes_[1] = new (std::nothrow) float[kFramesPerBlock];
    block_pcm_ = new (std::nothrow) std::int16_t[kFramesPerBlock * 2u];
    if (planes_[0] == nullptr || planes_[1] == nullptr || block_pcm_ == nullptr) {
        close();
        return false;
    }

    decode_pos_ = info_.first_valid_sample;
    valid_end_ = info_.first_valid_sample + static_cast<std::int32_t>(info_.total_samples);
    block_cursor_ = 0;
    skip_frames_ = info_.first_valid_sample / static_cast<std::int32_t>(info_.frames_per_block);
    loop_count_ = 0;
    block_frames_ = 0;
    return true;
}

void Stream::close() noexcept {
    if (decoder_ != nullptr) {
        atrac3p_free(decoder_);
        decoder_ = nullptr;
    }
    if (decoder3_ != nullptr) {
        atrac3_free(decoder3_);
        decoder3_ = nullptr;
    }
    delete[] planes_[0];
    delete[] planes_[1];
    delete[] block_pcm_;
    planes_[0] = nullptr;
    planes_[1] = nullptr;
    block_pcm_ = nullptr;
    info_ = StreamInfo{};
    decode_pos_ = 0;
    valid_end_ = 0;
    block_cursor_ = 0;
    skip_frames_ = 0;
    loop_count_ = 0;
    block_frames_ = 0;
}

std::uint32_t Stream::samples_remaining() const noexcept {
    if (valid_end_ <= decode_pos_) return 0u;
    return static_cast<std::uint32_t>(valid_end_ - decode_pos_);
}

std::uint32_t Stream::blocks_remaining() const noexcept {
    if (block_cursor_ >= info_.total_blocks) return 0u;
    return info_.total_blocks - block_cursor_;
}

bool Stream::finished() const noexcept {
    if (info_.has_loop && loop_count_ != 0) return false;
    return decode_pos_ >= valid_end_;
}

bool Stream::decode_block(const std::uint8_t *block) {
    int frames = 0;
    const int fpb = static_cast<int>(info_.frames_per_block);
    const int result = info_.plus
        ? atrac3p_decode_frame(decoder_, planes_, &frames, block,
                               static_cast<int>(info_.block_align))
        : atrac3_decode_frame(decoder3_, planes_, &frames, block,
                              static_cast<int>(info_.block_align));
    if (result < 0 || frames <= 0 || frames > fpb) {
        // Un bloque corrupto no debe cortar la musica: se entrega silencio y se
        // sigue con el siguiente. PPSSPP hace algo equivalente en el HLE.
        std::memset(planes_[0], 0, kFramesPerBlock * sizeof(float));
        std::memset(planes_[1], 0, kFramesPerBlock * sizeof(float));
        frames = fpb;
    }

    const float *left = planes_[0];
    const float *right = info_.channels == 1u ? planes_[0] : planes_[1];
    for (int i = 0; i < frames; ++i) {
        block_pcm_[i * 2] = clamp16(left[i]);
        block_pcm_[i * 2 + 1] = clamp16(right[i]);
    }
    block_frames_ = static_cast<std::size_t>(frames);
    return result >= 0;
}

void Stream::rewind_to_loop() {
    const std::int32_t seek = static_cast<std::int32_t>(info_.loop_start);
    std::int32_t block = seek / static_cast<std::int32_t>(info_.frames_per_block);
    if (block < 0) block = 0;

    // Decodificar (y descartar) el bloque anterior ceba el solapamiento
    // MDCT/IPQF, asi que la primera trama tras el salto es correcta.
    if (block > 0) {
        block_cursor_ = static_cast<std::uint32_t>(block - 1);
        skip_frames_ = 1;
    } else {
        block_cursor_ = 0;
        skip_frames_ = 0;
    }
    decode_pos_ = seek;
    block_frames_ = 0;
    if (loop_count_ > 0) --loop_count_;
}

std::size_t Stream::decode(const std::uint8_t *frames, std::size_t bytes,
                           std::int16_t *out, std::size_t out_frames, bool &end) {
    end = false;
    if (!is_open() || frames == nullptr || out == nullptr || out_frames == 0u) {
        end = true;
        return 0u;
    }

    const std::size_t stride = info_.block_align;
    auto block_at = [&](std::uint32_t index) -> const std::uint8_t * {
        const std::size_t byte_offset = static_cast<std::size_t>(index) * stride;
        if (byte_offset + stride > bytes) return nullptr;
        return frames + byte_offset;
    };

    // Cebado: decodificar y descartar los bloques previos al primer sample.
    while (skip_frames_ > 0) {
        const std::uint8_t *block = block_at(block_cursor_);
        if (block == nullptr) {
            end = true;
            return 0u;
        }
        decode_block(block);
        ++block_cursor_;
        --skip_frames_;
    }

    if (decode_pos_ >= valid_end_) {
        end = true;
        return 0u;
    }
    const std::uint8_t *block = block_at(block_cursor_);
    if (block == nullptr) {
        end = true;
        return 0u;
    }
    decode_block(block);
    ++block_cursor_;

    const std::size_t offset =
        static_cast<std::size_t>(decode_pos_) % info_.frames_per_block;
    if (offset >= block_frames_) {
        end = true;
        return 0u;
    }
    std::size_t count = block_frames_ - offset;
    count = std::min<std::size_t>(count, samples_remaining());
    count = std::min<std::size_t>(count, out_frames);

    std::memcpy(out, block_pcm_ + offset * 2u,
                count * 2u * sizeof(std::int16_t));
    decode_pos_ += static_cast<std::int32_t>(count);

    if (info_.has_loop && loop_count_ != 0 &&
        (decode_pos_ >= valid_end_ || decode_pos_ > static_cast<std::int32_t>(info_.loop_end))) {
        rewind_to_loop();
    } else if (decode_pos_ >= valid_end_) {
        end = true;
    }
    return count;
}

}  // namespace psprecomp::atrac

// Prueba del audio ATRAC3+ de un PSMF con el mismo camino que el HLE.
//
//   pmf_audio_test <in.pmf> [out.wav]
//
// Extrae los bloques ATRAC3+ del PMF (pmf_demux), los decodifica
// (pmf_audio -> atrac_decoder) y comprueba que el resultado es plausible:
// bloques presentes, duracion parecida a la del video, PCM no silencio y
// estereo real. Con `out.wav` deja el PCM en un WAV s16 para escucharlo.
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#include "pmf_audio.hpp"
#include "pmf_demux.hpp"

namespace {

void put16(std::vector<std::uint8_t> &b, std::uint16_t v) {
    b.push_back(static_cast<std::uint8_t>(v));
    b.push_back(static_cast<std::uint8_t>(v >> 8));
}
void put32(std::vector<std::uint8_t> &b, std::uint32_t v) {
    put16(b, static_cast<std::uint16_t>(v));
    put16(b, static_cast<std::uint16_t>(v >> 16));
}
void tag(std::vector<std::uint8_t> &b, const char *t) { b.insert(b.end(), t, t + 4); }

bool write_wav(const char *path, const std::vector<std::int16_t> &pcm) {
    std::vector<std::uint8_t> h;
    const std::uint32_t data = static_cast<std::uint32_t>(pcm.size() * 2u);
    tag(h, "RIFF");
    put32(h, 36u + data);
    tag(h, "WAVEfmt ");
    put32(h, 16);
    put16(h, 1);       // PCM
    put16(h, 2);       // estereo
    put32(h, 44100);
    put32(h, 44100u * 4u);
    put16(h, 4);
    put16(h, 16);
    tag(h, "data");
    put32(h, data);
    std::FILE *f = std::fopen(path, "wb");
    if (f == nullptr) return false;
    std::fwrite(h.data(), 1, h.size(), f);
    std::fwrite(pcm.data(), 2, pcm.size(), f);
    std::fclose(f);
    return true;
}

}  // namespace

int main(int argc, char **argv) {
    if (argc < 2) {
        std::fprintf(stderr, "uso: %s in.pmf [out.wav]\n", argv[0]);
        return 2;
    }
    psprecomp::PmfVideo v;
    std::string err;
    if (!psprecomp::pmf_demux_file(argv[1], v, err)) {
        std::fprintf(stderr, "demux: %s\n", err.c_str());
        return 1;
    }
    std::printf("bloques ATRAC3+: %u de %u B, %zu AU de video\n", v.atrac_block_count,
                v.atrac_block_size, v.aus.size());

    std::vector<std::int16_t> pcm;
    if (!psprecomp::pmf_decode_atrac(v.atrac_blocks.data(), v.atrac_block_count,
                                     v.atrac_block_size, pcm) ||
        pcm.empty()) {
        std::printf("FALLO: no se pudo decodificar el audio del PMF\n");
        return 1;
    }

    const std::size_t frames = pcm.size() / 2u;
    const double audio_s = static_cast<double>(frames) / 44100.0;
    // El video va a 29,97 fps; el audio puede ser algo mas largo (cierre).
    const double video_s = static_cast<double>(v.aus.size()) * 3003.0 / 90000.0;
    std::uint64_t energy = 0;
    std::size_t stereo_diff = 0;
    int peak = 0;
    for (std::size_t i = 0; i < frames; ++i) {
        const int l = pcm[i * 2u];
        const int r = pcm[i * 2u + 1u];
        if (l != r) ++stereo_diff;
        const int a = l < 0 ? -l : l;
        const int b = r < 0 ? -r : r;
        if (a > peak) peak = a;
        if (b > peak) peak = b;
        energy += static_cast<std::uint64_t>(static_cast<std::int64_t>(l) * l);
        energy += static_cast<std::uint64_t>(static_cast<std::int64_t>(r) * r);
    }
    const double rms = std::sqrt(static_cast<double>(energy) /
                                 static_cast<double>(frames * 2u));
    std::printf("PCM: %zu frames (%.2f s), video %.2f s, pico=%d, rms=%.1f, "
                "estereo %.1f %%\n",
                frames, audio_s, video_s, peak, rms,
                100.0 * static_cast<double>(stereo_diff) / static_cast<double>(frames));

    int failures = 0;
    if (v.atrac_block_count == 0u || v.atrac_block_size != 744u) {
        std::printf("FALLO: bloques ATRAC3+ ausentes o de tamano inesperado\n");
        ++failures;
    }
    if (std::fabs(audio_s - video_s) > 2.0) {
        std::printf("FALLO: duracion de audio y video no cuadra (%.2f vs %.2f s)\n",
                    audio_s, video_s);
        ++failures;
    }
    if (peak == 0) {
        std::printf("FALLO: PCM en silencio\n");
        ++failures;
    }
    if (stereo_diff * 10u < frames) {
        std::printf("FALLO: el audio parece mono (L==R en casi todas las muestras)\n");
        ++failures;
    }
    if (argc > 2 && !write_wav(argv[2], pcm)) {
        std::printf("FALLO: no se pudo escribir %s\n", argv[2]);
        ++failures;
    }
    if (failures != 0) {
        std::printf("pmf_audio_test con %d fallos\n", failures);
        return 1;
    }
    std::printf("pmf_audio_test OK\n");
    return 0;
}

// Prueba de punta a punta del decodificador ATRAC3+ con un AFS real.
//
//   atrac_test [0_sound.afs] [indice_stream] [bloques]
//
// Lee el AFS (magic "AFS\0" + num + tabla {offset,size}), carga solo el stream
// pedido y lo decodifica con profiles/pes6/host/atrac_decoder (el mismo que usa
// el HLE de sceAtrac3plus). Informa frames, pico y RMS: pico=0 significaria que
// el camino de musica no produce audio. Con `--out` vuelca s16le estereo.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <cmath>
#include <string>
#include <vector>

#include "atrac_decoder.hpp"

namespace {

std::uint32_t read_u32(const std::uint8_t *p) {
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) |
           (static_cast<std::uint32_t>(p[3]) << 24);
}

// Contenedor de PES 6: no es un AFS estandar (la cabecera de 0x8000 son 16
// descriptores y los streams son RIFF seguidos). Se localiza el stream N
// recorriendo el fichero por cabeceras RIFF.
bool find_riff(const char *path, std::uint32_t index, std::uint64_t &offset,
               std::uint64_t &size) {
    std::FILE *f = std::fopen(path, "rb");
    if (f == nullptr) return false;
    if (std::fseek(f, 0, SEEK_END) != 0) {
        std::fclose(f);
        return false;
    }
    const long total = std::ftell(f);
    std::uint32_t found = 0;
    std::uint8_t head[12];
    for (long pos = 0; pos + 12 <= total;) {
        if (std::fseek(f, pos, SEEK_SET) != 0) break;
        if (std::fread(head, 1, sizeof(head), f) != sizeof(head)) break;
        if (std::memcmp(head, "RIFF", 4) == 0) {
            const std::uint64_t riff_size = read_u32(head + 4) + 8ull;
            if (riff_size > 44u && static_cast<std::uint64_t>(pos) + riff_size <=
                                       static_cast<std::uint64_t>(total)) {
                if (found == index) {
                    offset = static_cast<std::uint64_t>(pos);
                    size = riff_size;
                    std::fclose(f);
                    return true;
                }
                ++found;
                pos += static_cast<long>(riff_size);
                continue;
            }
        }
        ++pos;
    }
    std::fclose(f);
    return false;
}

bool read_file(const char *path, std::uint64_t offset, std::uint64_t size,
               std::vector<std::uint8_t> &out) {
    std::FILE *f = std::fopen(path, "rb");
    if (f == nullptr) return false;
    if (std::fseek(f, static_cast<long>(offset), SEEK_SET) != 0) {
        std::fclose(f);
        return false;
    }
    out.resize(static_cast<std::size_t>(size));
    const std::size_t got = std::fread(out.data(), 1, out.size(), f);
    std::fclose(f);
    out.resize(got);
    return got == size;
}

}  // namespace

int main(int argc, char **argv) {
    const char *path = argc > 1 ? argv[1] : "assets/0_sound.afs";
    const std::uint32_t index = argc > 2 ? static_cast<std::uint32_t>(std::strtoul(argv[2], nullptr, 0)) : 0u;
    const std::uint32_t max_blocks = argc > 3 ? static_cast<std::uint32_t>(std::strtoul(argv[3], nullptr, 0)) : 8u;
    const char *out_path = nullptr;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--out") == 0 && i + 1 < argc) out_path = argv[++i];
    }

    std::vector<std::uint8_t> header;
    if (!read_file(path, 0, 8, header) || header.size() < 8) {
        std::fprintf(stderr, "no se pudo leer %s\n", path);
        return 1;
    }
    std::uint64_t offset = 0;
    std::uint64_t size = 0;
    if (std::memcmp(header.data(), "AFS\0", 4) == 0) {
        const std::uint32_t count = read_u32(header.data() + 4);
        if (index >= count) {
            std::fprintf(stderr, "stream %u fuera de rango (AFS con %u)\n", index, count);
            return 1;
        }
        std::vector<std::uint8_t> entry;
        if (!read_file(path, 8 + static_cast<std::uint64_t>(index) * 8, 8, entry)) {
            std::fprintf(stderr, "tabla AFS truncada\n");
            return 1;
        }
        offset = read_u32(entry.data());
        size = read_u32(entry.data() + 4);
        std::printf("AFS %s: %u streams, stream %u en %llu (%llu B)\n", path, count, index,
                    static_cast<unsigned long long>(offset),
                    static_cast<unsigned long long>(size));
    } else if (find_riff(path, index, offset, size)) {
        std::printf("%s: contenedor propio, stream RIFF %u en %llu (%llu B)\n", path,
                    index, static_cast<unsigned long long>(offset),
                    static_cast<unsigned long long>(size));
    } else {
        std::fprintf(stderr, "%s: no se encontro el stream RIFF %u\n", path, index);
        return 1;
    }

    std::vector<std::uint8_t> riff;
    if (!read_file(path, offset, size, riff)) {
        std::fprintf(stderr, "no se pudo leer el stream\n");
        return 1;
    }

    psprecomp::atrac::StreamInfo info{};
    if (!psprecomp::atrac::parse_stream(riff.data(), riff.size(), info)) {
        std::fprintf(stderr, "el stream no es ATRAC valido a 44100 Hz\n");
        return 1;
    }
    std::printf("%s %.0f Hz %u ch, bloque %u B, %u bloques, %u muestras\n",
                info.plus ? "ATRAC3+" : "ATRAC3", static_cast<double>(info.sample_rate),
                info.channels, info.block_align, info.total_blocks, info.total_samples);

    psprecomp::atrac::Stream stream;
    if (!stream.open(riff.data(), riff.size())) {
        std::fprintf(stderr, "no se pudo abrir el decoder\n");
        return 1;
    }

    const std::uint8_t *data = riff.data() + info.data_offset;
    const std::size_t data_bytes =
        riff.size() > info.data_offset ? riff.size() - info.data_offset : 0u;
    std::vector<std::int16_t> pcm(2048u * 2u);
    std::FILE *out = out_path != nullptr ? std::fopen(out_path, "wb") : nullptr;
    std::uint64_t frames_total = 0;
    std::uint64_t energy = 0;
    int peak = 0;
    for (std::uint32_t block = 0; block < max_blocks; ++block) {
        bool end = false;
        const std::size_t frames = stream.decode(data, data_bytes, pcm.data(), 2048u, end);
        if (frames == 0u) break;
        if (out != nullptr) std::fwrite(pcm.data(), sizeof(std::int16_t) * 2u, frames, out);
        for (std::size_t i = 0; i < frames * 2u; ++i) {
            const int v = pcm[i];
            const int a = v < 0 ? -v : v;
            if (a > peak) peak = a;
            energy += static_cast<std::uint64_t>(static_cast<std::int64_t>(v) * v);
        }
        frames_total += frames;
        if (end) break;
    }
    if (out != nullptr) std::fclose(out);
    const double seconds = static_cast<double>(frames_total) / 44100.0;
    const double rms = frames_total != 0u
                           ? std::sqrt(static_cast<double>(energy) /
                                       static_cast<double>(frames_total * 2u))
                           : 0.0;
    std::printf("decodificado: %llu frames (%.2f s), pico=%d, rms=%.1f\n",
                static_cast<unsigned long long>(frames_total), seconds, peak, rms);
    if (frames_total == 0u) {
        std::printf("FALLO: el decoder no entrego muestras\n");
        return 1;
    }
    if (peak == 0) {
        std::printf("AVISO: PCM en silencio (pico 0)\n");
        return 1;
    }
    std::printf("atrac_test OK\n");
    return 0;
}

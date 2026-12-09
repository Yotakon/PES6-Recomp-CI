// Decodifica un PMF con el mismo decoder del HLE (AvcStreamDecoder) y deja
// los fotogramas en PPM para compararlos con una referencia (ffmpeg/oraculo).
//
//   pmf_decode_test <fichero.pmf> [frames] [--out DIR]
//
// Sale con 77 (SKIP en ctest) si la plataforma no tiene MediaCodec.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "avc_decoder.hpp"

namespace {

bool write_ppm(const std::string &path, const psprecomp::AvcFrame &f) {
    std::FILE *out = std::fopen(path.c_str(), "wb");
    if (out == nullptr) return false;
    std::fprintf(out, "P6\n%u %u\n255\n", f.width, f.height);
    for (std::uint32_t y = 0; y < f.height; ++y) {
        const std::uint8_t *row = f.rgba.data() + std::size_t(y) * f.width * 4u;
        for (std::uint32_t x = 0; x < f.width; ++x) std::fwrite(row + x * 4u, 1, 3, out);
    }
    std::fclose(out);
    return true;
}

}  // namespace

int main(int argc, char **argv) {
    if (argc < 2) {
        std::fprintf(stderr, "uso: pmf_decode_test <pmf> [frames] [--out DIR]\n");
        return 2;
    }
    const char *path = argv[1];
    int want = 60;
    std::string out_dir;
    for (int i = 2; i < argc; ++i) {
        if (std::strcmp(argv[i], "--out") == 0 && i + 1 < argc) {
            out_dir = argv[++i];
        } else if (argv[i][0] != '-') {
            want = std::atoi(argv[i]);
        }
    }

    psprecomp::AvcStreamDecoder decoder;
    if (!decoder.start(path)) {
        std::printf("SKIP: sin MediaCodec en esta plataforma\n");
        return 77;
    }
    std::printf("PMF %s: %zu AU, %ux%u\n", path, decoder.au_count(), decoder.width(),
                decoder.height());

    std::uint64_t total_bytes = 0;
    int got = 0;
    for (; got < want; ++got) {
        psprecomp::AvcFrame frame;
        if (!decoder.pop_frame(frame, 3000)) break;
        total_bytes += frame.rgba.size();
        if (!out_dir.empty()) {
            char name[512];
            std::snprintf(name, sizeof(name), "%s/frame_%04d.ppm", out_dir.c_str(), got);
            write_ppm(name, frame);
        }
        if (got == 0) {
            std::printf("frame 0: %ux%u, %zu B RGBA\n", frame.width, frame.height,
                        frame.rgba.size());
        }
    }
    std::printf("decodificados %d frames (%llu B)\n", got,
                static_cast<unsigned long long>(total_bytes));
    if (got == 0) {
        std::printf("FALLO: el decoder no entrego ningun frame\n");
        return 1;
    }
    if (got < want) {
        std::printf("AVISO: solo %d de %d frames (decoder=%d fin=%d)\n", got, want,
                    int(decoder.active()), int(decoder.finished()));
    }
    std::printf("pmf_decode_test OK\n");
    return 0;
}

// Decodifica el audio ATRAC3+ de un PSMF y lo guarda como WAV s16.
//   g++ -std=c++20 -O2 -I profiles/pes6/host tools/pmf_audio_test.cpp \
//     profiles/pes6/host/pmf_demux.cpp profiles/pes6/host/pmf_audio.cpp \
//     profiles/pes6/host/atrac_decoder.cpp third_party/at3_standalone/*.cpp -o /tmp/pmf_audio_test
//   /tmp/pmf_audio_test pes6.pmf /tmp/pes6.wav [/tmp/pes6.at3]
#include <cstdio>

#include "pmf_audio.hpp"
#include "pmf_demux.hpp"

int main(int argc, char **argv) {
    if (argc < 3) { std::fprintf(stderr, "uso: %s in.pmf out.wav [out.at3]\n", argv[0]); return 2; }
    psprecomp::PmfVideo v;
    std::string err;
    if (!psprecomp::pmf_demux_file(argv[1], v, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
    std::printf("bloques ATRAC3+: %u de %u B\n", v.atrac_block_count, v.atrac_block_size);
    std::vector<std::int16_t> pcm;
    if (!psprecomp::pmf_decode_atrac(v.atrac_blocks.data(), v.atrac_block_count, v.atrac_block_size, pcm)) {
        std::fprintf(stderr, "no se pudo decodificar\n");
        return 1;
    }
    std::printf("PCM: %zu muestras estereo (%.2f s)\n", pcm.size() / 2, pcm.size() / 2 / 44100.0);
    std::FILE *o = std::fopen(argv[2], "wb");
    const std::uint32_t data = static_cast<std::uint32_t>(pcm.size() * 2), rate = 44100, br = rate * 4;
    const std::uint16_t ch = 2, ba = 4, bits = 16, pcmtag = 1;
    const std::uint32_t riff = 36 + data, fmtsz = 16;
    std::fwrite("RIFF", 1, 4, o); std::fwrite(&riff, 4, 1, o); std::fwrite("WAVEfmt ", 1, 8, o);
    std::fwrite(&fmtsz, 4, 1, o); std::fwrite(&pcmtag, 2, 1, o); std::fwrite(&ch, 2, 1, o);
    std::fwrite(&rate, 4, 1, o); std::fwrite(&br, 4, 1, o); std::fwrite(&ba, 2, 1, o); std::fwrite(&bits, 2, 1, o);
    std::fwrite("data", 1, 4, o); std::fwrite(&data, 4, 1, o);
    std::fwrite(pcm.data(), 2, pcm.size(), o);
    std::fclose(o);
    return 0;
}

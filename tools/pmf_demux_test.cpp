// Prueba del demuxer PSMF en el host.
//   g++ -std=c++17 -O1 -I profiles/pes6/host tools/pmf_demux_test.cpp
//       profiles/pes6/host/pmf_demux.cpp -o /tmp/pmf_demux_test
//   /tmp/pmf_demux_test pes6.pmf /tmp/pes6.h264
// Escribe el elementary stream Annex-B para compararlo con ffmpeg y muestra
// recuentos de AU, dimensiones y PTS.
#include <cstdio>

#include "pmf_demux.hpp"

int main(int argc, char **argv) {
    if (argc < 2) {
        std::fprintf(stderr, "uso: %s fichero.pmf [salida.h264]\n", argv[0]);
        return 2;
    }
    psprecomp::PmfVideo v;
    std::string err;
    if (!psprecomp::pmf_demux_file(argv[1], v, err)) {
        std::fprintf(stderr, "error: %s\n", err.c_str());
        return 1;
    }
    std::printf("%ux%u  AU=%zu  ES=%zu B  sps=%zu pps=%zu\n", v.width, v.height,
                v.aus.size(), v.es.size(), v.sps.size(), v.pps.size());
    std::printf("pts primero=%lld ultimo=%lld  dts primero=%lld\n",
                (long long)v.aus.front().pts, (long long)v.aus.back().pts,
                (long long)v.aus.front().dts);
    std::size_t nopts = 0, nonmono = 0;
    long long prev = -1;
    for (const auto &au : v.aus) {
        if (au.pts < 0) ++nopts;
        if (au.pts < prev) ++nonmono;
        prev = au.pts;
    }
    std::printf("sin pts=%zu  pts no crecientes=%zu\n", nopts, nonmono);
    if (argc > 2) {
        if (std::FILE *o = std::fopen(argv[2], "wb")) {
            std::fwrite(v.es.data(), 1, v.es.size(), o);
            std::fclose(o);
        }
    }
    return 0;
}

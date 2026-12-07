// Demuxer minimo de PSMF (cabecera de 0x800 B + MPEG-PS) para extraer el
// video H.264 de pes6.pmf. Independiente de la plataforma: se prueba en el
// host con tools/pmf_demux_test.cpp y lo usa el decoder de Android.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace psprecomp {

struct PmfAu {
    std::size_t offset = 0;   // en PmfVideo::es
    std::size_t size = 0;
    std::int64_t pts = -1;    // 90 kHz, -1 si no consta
    std::int64_t dts = -1;
};

struct PmfVideo {
    std::uint32_t width = 480u;
    std::uint32_t height = 272u;
    std::vector<std::uint8_t> es;     // Annex-B, todos los AU concatenados
    std::vector<PmfAu> aus;
    std::vector<std::uint8_t> sps;    // con start code 00 00 00 01
    std::vector<std::uint8_t> pps;

    // Audio ATRAC3+ del stream privado 0xBD: bloques de datos concatenados
    // (cada uno `atrac_block_size` B, sin las cabeceras de 8 B del AU).
    std::vector<std::uint8_t> atrac_blocks;
    std::uint32_t atrac_block_size = 0;   // 744 en PES 6
    std::uint32_t atrac_block_count = 0;
};

// Carga y demultiplexa. Devuelve false (y `error`) si no es un PSMF valido o
// no hay video.
bool pmf_demux_file(const std::string &path, PmfVideo &out, std::string &error);
bool pmf_demux_memory(const std::uint8_t *data, std::size_t size, PmfVideo &out,
                      std::string &error);

}  // namespace psprecomp

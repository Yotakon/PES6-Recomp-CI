// Decodifica el audio ATRAC3+ de un PSMF a PCM s16 estereo 44,1 kHz con el
// decoder de PPSSPP (atrac_decoder). Independiente de la plataforma.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace psprecomp {

// `blocks` = `count` bloques de `block_size` B (744 en PES 6). `pcm` recibe
// s16 entrelazado (L,R). Devuelve false si el decoder rechaza el stream.
bool pmf_decode_atrac(const std::uint8_t *blocks, std::size_t count,
                      std::size_t block_size, std::vector<std::int16_t> &pcm);

}  // namespace psprecomp

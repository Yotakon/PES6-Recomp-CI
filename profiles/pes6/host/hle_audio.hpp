// HLE de audio del perfil PES 6.
//
// El host puede registrar un sink para recibir el PCM final (44.100 Hz,
// estereo, s16 entrelazado) que produce sceAudio. Sin sink, si existe la
// variable PES6_AUDIO_DUMP se vuelca PCM crudo a ese fichero; si no, el audio
// se mezcla y se descarta para no frenar el bring-up.
#pragma once

#include <cstddef>
#include <cstdint>

namespace psprecomp {

class Runtime;

// `frames` es el numero de muestras por canal; el buffer contiene
// frames * 2 valores s16 (L,R,L,R...). El sink se ejecuta en el hilo del
// emulador: debe copiar o encolar y, si quiere marcar el ritmo real, bloquear
// hasta que el dispositivo consuma el bloque.
using Pes6AudioSink = void (*)(const std::int16_t *frames, std::size_t frame_count,
                               std::uint32_t sample_rate, void *user);

void pes6_audio_set_sink(Pes6AudioSink sink, void *user) noexcept;

// Registra sceAudio, sceSasCore y sceAtrac3plus. Se llama desde
// pes6_install_core_hle().
void pes6_install_audio_hle(Runtime &rt);

}  // namespace psprecomp

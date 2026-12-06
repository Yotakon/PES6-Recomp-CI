// Salida PCM a un dispositivo real. En Android usa AAudio (bloqueante); en
// otras plataformas no hace nada y deja el volcado PCM como fallback.
#pragma once

namespace psprecomp {

// Abre el dispositivo y registra el sink en hle_audio. Devuelve false si no
// hay dispositivo, si PES6_AUDIO_DUMP esta definido o si PES6_AUDIO_DEVICE=0.
bool pes6_audio_open_device();
void pes6_audio_close_device();

}  // namespace psprecomp

// Decoder ATRAC3+ real para el HLE de sceAtrac3plus del perfil PES 6.
//
// Envuelve el decoder standalone de PPSSPP/FFmpeg vendorizado en
// third_party/at3_standalone (LGPL-2.1; ver THIRD_PARTY.md). El perfil PES 6
// solo usa ATRAC3+ estereo a 44100 Hz con bloques de 744 B (RIFF WAVE
// WAVE_FORMAT_EXTENSIBLE con el GUID de Sony), asi que la validacion es
// estricta y cualquier otro flujo deja el HLE en el modo de silencio anterior.
//
// Modelo de reproduccion: replica el de PPSSPP (Core/HLE/AtracCtx2.cpp), que a
// su vez imita al hardware:
//   * `fact.dwSampleLength` son las muestras validas y `fact[1]` el retardo del
//     codificador.
//   * El primer sample valido es `0x170 + fact[1]`; el stream empieza con uno
//     o dos bloques de cebado que se decodifican y se descartan para que el
//     solapamiento MDCT/IPQF sea correcto.
//   * El primer `decode()` puede devolver menos de 2048 frames porque empieza a
//     mitad de bloque; el ultimo tambien, porque `fact` no esta alineado.
//   * El loop de `smpl` se aplica a saltos de bloque, como en PPSSPP.
#pragma once

#include <cstddef>
#include <cstdint>

struct ATRAC3PContext;
struct ATRAC3Context;

namespace psprecomp::atrac {

// Muestras por bloque ATRAC3+ (16 subbandas x 128 muestras).
inline constexpr std::size_t kFramesPerBlock = 2048;
// Tamano de bloque que usan los streams de PES 6 (64 kbps estereo).
inline constexpr std::uint16_t kBlockAlign = 744;
inline constexpr std::uint32_t kSampleRate = 44100;

// Metadatos leidos del RIFF. Los campos de loop ya incluyen el retardo
// constante del codec (0x170), igual que el estado interno de playback.
struct StreamInfo {
    std::uint32_t riff_size = 0;    // bytes declarados por RIFF (0 si no se pudo leer)
    std::uint16_t channels = 0;
    std::uint32_t sample_rate = 0;
    std::uint16_t block_align = 0;
    bool plus = true;                    // true = ATRAC3+, false = ATRAC3 (fmt 0x270)
    std::uint32_t frames_per_block = 2048; // 2048 (ATRAC3+) o 1024 (ATRAC3)
    std::int32_t codec_delay = 0x170;    // 0x170 (ATRAC3+) o 0x45 (ATRAC3)
    std::uint8_t extra[14] = {};         // extradata del fmt de ATRAC3
    std::uint16_t extra_size = 0;

    std::uint32_t data_offset = 0;  // bytes desde el inicio del RIFF al 1er bloque
    std::uint32_t data_size = 0;    // bytes del chunk `data`
    std::uint32_t total_blocks = 0; // data_size / block_align
    std::uint32_t total_samples = 0; // muestras validas (fact, o bloques si falta)
    std::int32_t first_sample_offset = 0; // fact[1] (retardo del codificador)
    std::int32_t first_valid_sample = 0;  // 0x170 + first_sample_offset

    bool has_loop = false;
    std::uint32_t loop_start = 0;  // smpl loop start + 0x170
    std::uint32_t loop_end = 0;    // smpl loop end + 0x170
};

// Lee y valida el RIFF de un buffer del guest. Acepta ATRAC3+ (WAVE_FORMAT_
// EXTENSIBLE con el GUID de Sony) y ATRAC3 (fmt 0x270), mono o estereo, 44100 Hz
// y cualquier block_align valido. Devuelve false si no es ninguno de ellos o si
// el RIFF esta truncado. La salida de Stream::decode es siempre estereo s16
// (el mono se duplica).
// En caso de exito rellena `info`.
bool parse_stream(const std::uint8_t *data, std::size_t size, StreamInfo &info);

// Decoder de un unico stream. No es copiable porque posee el contexto del
// codec; se puede mover para guardarlo en el mapa de IDs del HLE.
class Stream {
public:
    Stream() = default;
    ~Stream();
    Stream(const Stream &) = delete;
    Stream &operator=(const Stream &) = delete;
    Stream(Stream &&other) noexcept;
    Stream &operator=(Stream &&other) noexcept;

    // Parsea el RIFF y crea el decoder. `riff` debe apuntar al byte 'R'.
    [[nodiscard]] bool open(const std::uint8_t *riff, std::size_t riff_size);
    void close() noexcept;
    [[nodiscard]] bool is_open() const noexcept {
        return decoder_ != nullptr || decoder3_ != nullptr;
    }
    [[nodiscard]] const StreamInfo &info() const noexcept { return info_; }

    // Contador de loops de sceAtracSetLoopNum: 0 = sin loop, <0 = infinito,
    // >0 = repeticiones que quedan.
    void set_loop_count(std::int32_t loops) noexcept { loop_count_ = loops; }
    [[nodiscard]] std::int32_t loop_count() const noexcept { return loop_count_; }

    // Muestras validas que aun no se han entregado.
    [[nodiscard]] std::uint32_t samples_remaining() const noexcept;
    // Bloques codificados que aun no se han leido del chunk `data`.
    [[nodiscard]] std::uint32_t blocks_remaining() const noexcept;
    // Muestra global (en coordenadas del stream decodificado) de la proxima
    // salida, y fin inclusive de la parte valida.
    [[nodiscard]] std::int32_t position() const noexcept { return decode_pos_; }
    [[nodiscard]] bool finished() const noexcept;

    // Decodifica el siguiente trozo (<= 2048 frames) a s16 entrelazado.
    // `frames` apunta al primer byte del chunk `data` (data_offset ya aplicado)
    // y `bytes` es lo disponible desde ahi. Devuelve los frames escritos (0 al
    // terminar o si el bloque no cabe en `bytes`) y pone `end`.
    std::size_t decode(const std::uint8_t *frames, std::size_t bytes,
                       std::int16_t *out, std::size_t out_frames, bool &end);

private:
    bool decode_block(const std::uint8_t *block);
    void rewind_to_loop();

    ATRAC3PContext *decoder_ = nullptr;
    ATRAC3Context *decoder3_ = nullptr;
    StreamInfo info_{};
    std::int32_t decode_pos_ = 0;   // proxima muestra a entregar
    std::int32_t valid_end_ = 0;    // fin exclusivo de la parte valida
    std::uint32_t block_cursor_ = 0; // proximo bloque a leer
    int skip_frames_ = 0;           // bloques a decodificar y descartar
    std::int32_t loop_count_ = 0;
    // Salida planar del decoder y version intercalada ya convertida.
    float *planes_[2] = {nullptr, nullptr};
    std::int16_t *block_pcm_ = nullptr;  // 2048 * 2 s16
    std::size_t block_frames_ = 0;       // frames decodificados en block_pcm_
};

}  // namespace psprecomp::atrac

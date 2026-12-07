// Decoder H.264 para sceMpeg: lee pes6.pmf entero (demuxer propio) y lo
// decodifica en un hilo con AMediaCodec (hardware) + AImageReader. Entrega
// fotogramas RGBA en orden de presentacion. En plataformas sin NDK Media
// (x86 de pruebas) `start()` devuelve false y sceMpeg usa el decoder nulo.
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace psprecomp {

struct AvcFrame {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> rgba;  // width*height*4, R,G,B,A
};

class AvcStreamDecoder {
public:
    AvcStreamDecoder();
    ~AvcStreamDecoder();

    // Carga el PSMF y arranca el hilo de decodificacion. Si ya habia uno, lo
    // reinicia desde el primer fotograma.
    bool start(const std::string &pmf_path);
    void stop();

    // Siguiente fotograma. Espera hasta `timeout_ms` si aun no esta listo.
    bool pop_frame(AvcFrame &out, int timeout_ms);

    bool active() const;            // hay un stream cargado y sin fallo
    bool finished() const;          // fin de stream y cola vacia (o fallo)
    std::uint32_t width() const;
    std::uint32_t height() const;
    std::size_t au_count() const;
    // PTS/DTS (90 kHz) del AU n-esimo; false si n esta fuera de rango.
    bool au_times(std::size_t n, std::int64_t &pts, std::int64_t &dts) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace psprecomp

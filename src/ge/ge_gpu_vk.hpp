// Backend GPU (Vulkan) del GE: dibuja los triangulos que entrega el
// rasterizador en una imagen por framebuffer y la presenta sin pasar por CPU.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "ge/ge_gpu.hpp"
#include "ge/ge_vulkan.hpp"

namespace pes6::ge {

class GpuRenderer final : public GpuBackend {
public:
    // `scale` multiplica la resolucion interna (1 = 512x272, 2 = 1024x544...).
    static std::unique_ptr<GpuRenderer> create(VulkanOffscreen &vk, std::uint32_t scale,
                                               std::string &error);
    ~GpuRenderer() override;

    [[nodiscard]] bool ok() const { return !broken_; }
    [[nodiscard]] std::uint32_t scale() const { return scale_; }

    // Envia lo pendiente y presenta el framebuffer `address` si el GE dibujo en
    // el hace poco. Devuelve false si hay que usar la ruta CPU (p. ej. buffers
    // de video que escribe el decodificador sin pasar por el GE).
    bool present(std::uint32_t address);

    // Hay imagen GPU para esa direccion (aunque este vieja). Sirve para decidir
    // entre "target obsoleto" (presentar el ultimo bueno) y "sin target" (CPU).
    [[nodiscard]] bool has_target(std::uint32_t address) const;

    // Copia el target GPU a RGBA8 (filas de arriba abajo) para volcarlo a PPM o
    // compararlo con el raster CPU. Solo para depuracion.
    bool read_target(std::uint32_t address, std::vector<std::uint8_t> &rgba);

    // Lee el target del ultimo dibujo (v.cur). Es el que interesa al reproducir
    // un frame: el GE puede haber dibujado en un buffer distinto del mostrado.
    bool read_current(std::vector<std::uint8_t> &rgba);

    // Copia una textura subida (handle) a RGBA8 para compararla con el decode
    // de la CPU. Solo depuracion.
    bool read_texture(std::uint32_t handle, std::vector<std::uint8_t> &rgba);

    void begin_target(std::uint32_t address, std::uint32_t stride,
                      std::uint32_t format) override;
    std::uint32_t find_texture(std::uint64_t key) override;
    std::uint32_t create_texture(std::uint64_t key, std::uint32_t w, std::uint32_t h,
                                 const std::uint8_t *rgba) override;
    void draw_triangles(const GpuDrawState &state, const GpuVertex *v,
                        std::size_t count) override;

    struct Impl;  // publico solo para los ayudantes internos del .cpp

private:
    void flush();
    GpuRenderer();
    std::unique_ptr<Impl> impl_;
    VulkanOffscreen *vk_ = nullptr;
    std::uint32_t scale_ = 1;
    bool broken_ = false;
};

}  // namespace pes6::ge

// Carga el ELF de PES 6 PSP en una imagen de memoria con sus direcciones reales.
// Cabecera: imagen de 32 MB, segmentos PT_LOAD y acceso por direccion guest.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace pes6 {

constexpr uint32_t kMainRamSize = 32u * 1024u * 1024u;
constexpr uint32_t kMainRamBase = 0x08000000u;

struct Segment {
    uint32_t vaddr;
    uint32_t filesz;
    uint32_t memsz;
    uint32_t flags;
};

class GuestImage {
public:
    GuestImage();

    // Carga los PT_LOAD del ELF (descifrado) en la RAM guest.
    bool load_elf(const std::string& path, std::string* error);

    uint32_t entry() const { return entry_; }
    const std::vector<Segment>& segments() const { return segments_; }

    uint8_t* ptr(uint32_t addr);
    const uint8_t* ptr(uint32_t addr) const;
    bool valid(uint32_t addr, uint32_t len) const;

    template <typename T>
    T read(uint32_t addr) const {
        T v{};
        const uint8_t* p = ptr(addr);
        if (p) {
            for (size_t i = 0; i < sizeof(T); ++i) {
                reinterpret_cast<uint8_t*>(&v)[i] = p[i];
            }
        }
        return v;
    }

    // Copia un overlay ya extraido del AFS a su direccion de carga.
    bool load_overlay(uint32_t addr, const uint8_t* data, size_t size);

private:
    std::vector<uint8_t> ram_;
    uint32_t entry_ = 0;
    std::vector<Segment> segments_;
};

}  // namespace pes6

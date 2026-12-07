// Implementacion del cargador ELF32 little-endian (PSP).
#include "image.hpp"

#include <cstdio>
#include <cstring>

namespace pes6 {
namespace {

uint16_t rd16(const uint8_t* p) { return uint16_t(p[0] | (p[1] << 8)); }
uint32_t rd32(const uint8_t* p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) |
           (uint32_t(p[3]) << 24);
}

}  // namespace

GuestImage::GuestImage() : ram_(kMainRamSize, 0) {}

uint8_t* GuestImage::ptr(uint32_t addr) {
    if (addr < kMainRamBase) return nullptr;
    const uint32_t off = addr - kMainRamBase;
    if (off >= ram_.size()) return nullptr;
    return ram_.data() + off;
}

const uint8_t* GuestImage::ptr(uint32_t addr) const {
    return const_cast<GuestImage*>(this)->ptr(addr);
}

bool GuestImage::valid(uint32_t addr, uint32_t len) const {
    if (addr < kMainRamBase) return false;
    return uint64_t(addr - kMainRamBase) + len <= ram_.size();
}

bool GuestImage::load_elf(const std::string& path, std::string* error) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) {
        *error = "no se puede abrir " + path;
        return false;
    }
    std::vector<uint8_t> file;
    std::fseek(f, 0, SEEK_END);
    long len = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (len <= 0) {
        std::fclose(f);
        *error = "fichero vacio";
        return false;
    }
    file.resize(static_cast<size_t>(len));
    size_t got = std::fread(file.data(), 1, file.size(), f);
    std::fclose(f);
    if (got != file.size()) {
        *error = "lectura incompleta";
        return false;
    }

    if (file.size() < 52 || std::memcmp(file.data(), "\x7f" "ELF", 4) != 0) {
        *error = "no es un ELF";
        return false;
    }
    const uint8_t* e = file.data();
    if (e[4] != 1 || e[5] != 1) {
        *error = "se esperaba ELF32 little-endian";
        return false;
    }
    entry_ = rd32(e + 24);
    const uint32_t phoff = rd32(e + 28);
    const uint16_t phentsize = rd16(e + 42);
    const uint16_t phnum = rd16(e + 44);
    if (phentsize < 32 || uint64_t(phoff) + uint64_t(phentsize) * phnum > file.size()) {
        *error = "tabla de segmentos fuera del fichero";
        return false;
    }

    for (uint16_t i = 0; i < phnum; ++i) {
        const uint8_t* ph = e + phoff + size_t(i) * phentsize;
        const uint32_t type = rd32(ph + 0);
        if (type != 1) continue;  // PT_LOAD
        Segment s{rd32(ph + 8), rd32(ph + 16), rd32(ph + 20), rd32(ph + 24)};
        if (!valid(s.vaddr, s.memsz) || uint64_t(rd32(ph + 4)) + s.filesz > file.size()) {
            *error = "segmento fuera de rango";
            return false;
        }
        if (s.filesz) {
            std::memcpy(ptr(s.vaddr), file.data() + rd32(ph + 4), s.filesz);
        }
        segments_.push_back(s);
    }
    if (segments_.empty()) {
        *error = "sin segmentos PT_LOAD";
        return false;
    }
    return true;
}

bool GuestImage::load_overlay(uint32_t addr, const uint8_t* data, size_t size) {
    if (!valid(addr, static_cast<uint32_t>(size))) return false;
    std::memcpy(ptr(addr), data, size);
    return true;
}

}  // namespace pes6

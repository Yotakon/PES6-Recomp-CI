// Mapa de RAM en vivo del host: heap, pilas de hilo, overlays montados y
// framebuffers, mas un volcado compacto `[ram]` para el log.
//
// Lo llena hle_core.cpp (que es quien ve las llamadas del juego) y lo usan los
// dos schedulers (play.cpp en el APK y main.cpp en el host nativo) para pedir
// pila a los hilos y para volcar el estado cuando el juego se bloquea.
//
// Objetivo: comparar lo que hay en RAM con el mapa estatico del juego
// (docs/MEMORIA.md) y detectar huecos: hilos que no arrancan, pilas que se
// pisan, overlays que otro modulo sobrescribio o heap agotado.
#pragma once

#include <cstdint>

namespace psprecomp {

class Runtime;

// ---- heap ---------------------------------------------------------------
// sceKernelAllocPartitionMemory / sceKernelFreePartitionMemory.
void pes6_ram_heap(std::uint32_t uid, const char *nombre, std::uint32_t tipo,
                   std::uint32_t addr, std::uint32_t tam);
void pes6_ram_heap_libre(std::uint32_t uid);

// ---- overlays -----------------------------------------------------------
// Overlay recien montado: guarda su ventana y, en el primer volcado, el hash
// del texto para detectar despues si otro modulo lo piso.
void pes6_ram_overlay(int id, const char *nombre, std::uint32_t load,
                      std::uint32_t text, std::uint32_t data, std::uint32_t bss,
                      Runtime &rt);

// ---- framebuffers -------------------------------------------------------
void pes6_ram_framebuffer(std::uint32_t addr, std::uint32_t stride,
                          std::uint32_t fmt);

// ---- pilas de hilo ------------------------------------------------------
// Reparte la zona 0x09F00000-0x09FF0000 segun el tamano pedido por el juego
// (a3 de sceKernelCreateThread). Devuelve 0 si no cabe; si cabe, deja en
// `base`/`tam` el bloque concedido. `pedido` 0 usa el minimo (4 KB).
std::uint32_t pes6_ram_pila_asignar(std::uint32_t uid, const char *nombre,
                                    std::uint32_t pedido, std::uint32_t *base,
                                    std::uint32_t *tam);
void pes6_ram_pila_liberar(std::uint32_t uid);
// true si cabe una pila de ese tamano sin sacar el hilo de la cola.
std::uint32_t pes6_ram_pila_cabe(std::uint32_t pedido);

// ---- volcado ------------------------------------------------------------
// Una sola vez por llamada: heap, pilas, overlays (con el hash del texto),
// framebuffers y RSS del proceso. `motivo` sale en la cabecera.
void pes6_ram_volcar(Runtime &rt, const char *motivo);

}  // namespace psprecomp

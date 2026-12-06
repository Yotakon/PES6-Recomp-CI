#pragma once

// Minimal architecture shim for the vendored PPSSPP at3_standalone decoder.
//
// atrac3plusdsp.cpp includes <ppsspp_config.h> to select a SIMD path. PPSSPP
// keeps that header at the root of its tree, not in ext/at3_standalone, so it
// is not part of the vendored directory. This file reproduces only the
// PPSSPP_ARCH() macros the decoder uses; it is not a copy of PPSSPP's own
// (much larger) ppsspp_config.h.

#define PPSSPP_ARCH(PPSSPP_FEATURE) (PPSSPP_ARCH_##PPSSPP_FEATURE)

#if defined(_M_IX86) || defined(__i386__)
#define PPSSPP_ARCH_X86 1
#define PPSSPP_ARCH_SSE2 1
#endif

#if (defined(_M_X64) || defined(__amd64__) || defined(__x86_64__)) && !defined(__EMSCRIPTEN__)
#define PPSSPP_ARCH_AMD64 1
#define PPSSPP_ARCH_SSE2 1
#endif

#if defined(__arm__)
#define PPSSPP_ARCH_ARM 1
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
#define PPSSPP_ARCH_ARM_NEON 1
#endif
#endif

#if defined(__aarch64__) || defined(_M_ARM64)
#define PPSSPP_ARCH_ARM64 1
#define PPSSPP_ARCH_ARM_NEON 1
#define PPSSPP_ARCH_ARM64_NEON 1
#endif

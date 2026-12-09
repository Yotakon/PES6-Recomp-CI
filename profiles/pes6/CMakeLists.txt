
set(PES6_PROFILE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
set(PES6_GENERATED_DIR "${PES6_PROFILE_DIR}/generated")
set(PES6_OVL_DIR "${PES6_PROFILE_DIR}/overlays")

# Audio ATRAC3+: wrapper propio + decodificador standalone de third_party.
# hle_audio.cpp usa psprecomp::atrac; sin estas fuentes el enlace falla.
set(PES6_ATRAC_DIR "${CMAKE_SOURCE_DIR}/third_party/at3_standalone")
set(PES6_ATRAC_SOURCES
    "${PES6_PROFILE_DIR}/host/atrac_decoder.cpp"
    "${PES6_ATRAC_DIR}/atrac3plus.cpp"
    "${PES6_ATRAC_DIR}/atrac3plusdec.cpp"
    "${PES6_ATRAC_DIR}/atrac3plusdsp.cpp"
    "${PES6_ATRAC_DIR}/atrac.cpp"
    "${PES6_ATRAC_DIR}/atrac3.cpp"
    "${PES6_ATRAC_DIR}/compat.cpp"
    "${PES6_ATRAC_DIR}/fft.cpp"
    "${PES6_ATRAC_DIR}/get_bits.cpp"
    "${PES6_ATRAC_DIR}/mem.cpp")

# GE: HLE, decodificador y presentacion (Vulkan si esta disponible)
set(PES6_GE_SOURCES
    "${PES6_PROFILE_DIR}/host/ge_hle.cpp"
    "${CMAKE_SOURCE_DIR}/src/ge/ge_list.cpp"
    "${CMAKE_SOURCE_DIR}/src/ge/ge_decode.cpp"
    "${CMAKE_SOURCE_DIR}/src/ge/ge_state.cpp"
    "${CMAKE_SOURCE_DIR}/src/ge/ge_raster.cpp"
    "${CMAKE_SOURCE_DIR}/src/ge/ge_opcodes.cpp"
    "${CMAKE_SOURCE_DIR}/src/ge/ge_formats.cpp"
    # ge_hle.cpp usa PerfTimer tambien sin Vulkan (CI host sin GPU).
    "${CMAKE_SOURCE_DIR}/src/ge/ge_perf.cpp")
set(PES6_GE_INCLUDES "${CMAKE_SOURCE_DIR}/src")
set(PES6_GE_LIBS "")
if(GE_VULKAN_INCLUDE AND GE_VULKAN_LIBRARY AND GLSLANG_VALIDATOR)
    list(APPEND PES6_GE_SOURCES
        "${CMAKE_SOURCE_DIR}/src/ge/ge_vulkan.cpp"
        "${CMAKE_SOURCE_DIR}/src/ge/ge_gpu_vk.cpp"
        "${CMAKE_SOURCE_DIR}/src/ge/ge_present.cpp"
        "${CMAKE_BINARY_DIR}/ge_shaders.hpp")
    list(APPEND PES6_GE_INCLUDES "${CMAKE_BINARY_DIR}" "${GE_VULKAN_INCLUDE}")
    list(APPEND PES6_GE_LIBS "${GE_VULKAN_LIBRARY}" ${CMAKE_DL_LIBS})
    set(PES6_GE_DEFS PES6_HAVE_VULKAN=1)
    # ge_shaders.hpp lo genera un custom command del CMake raiz; el target
    # tiene que esperar a que exista antes de compilar ge_vulkan.cpp.
    if(NOT TARGET pes6_ge_shaders)
        add_custom_target(pes6_ge_shaders
            DEPENDS "${CMAKE_BINARY_DIR}/ge_shaders.hpp")
    endif()
    set(PES6_GE_DEPS pes6_ge_shaders)
else()
    set(PES6_GE_DEFS "")
    set(PES6_GE_DEPS "")
endif()

# GE en una libreria de objetos: sus includes/defines de Vulkan no cambian las
# lineas de compilacion del corpus AOT (si cambiaran, se recompilaria entero).
add_library(pes6_ge_objects OBJECT ${PES6_GE_SOURCES})
target_include_directories(pes6_ge_objects PRIVATE ${PES6_GE_INCLUDES}
    "${PES6_PROFILE_DIR}/host"
    "${CMAKE_SOURCE_DIR}/third_party/PSPRecomp/include")
if(PES6_GE_DEFS)
    target_compile_definitions(pes6_ge_objects PRIVATE ${PES6_GE_DEFS})
endif()
if(PES6_GE_DEPS)
    add_dependencies(pes6_ge_objects ${PES6_GE_DEPS})
endif()

# Solo los dos ficheros de host que consultan PES6_HAVE_VULKAN; el corpus AOT
# conserva sus flags y no se recompila al activar/desactivar Vulkan.
if(PES6_GE_DEFS)
    set_source_files_properties(
        "${PES6_PROFILE_DIR}/host/main.cpp"
        "${PES6_PROFILE_DIR}/host/hle_core.cpp"
        PROPERTIES COMPILE_DEFINITIONS "${PES6_GE_DEFS}")
endif()

# Salida PCM real: AAudio es una libreria del sistema Android. Se comprueba
# que el compilador pueda usar la API (Android 26+); si no, audio_device.cpp
# compila a un stub y queda PES6_AUDIO_DUMP.
if(ANDROID AND ANDROID_PLATFORM)
    # Build NDK: la toolchain fija API 29 y el sysroot trae libaaudio.
    set(PES6_HAVE_AAUDIO ON)
elseif(ANDROID AND CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
    # Termux aarch64: su clang apunta a API 24 por defecto. Solo este fichero
    # necesita API 26+ para AAudio; el resto del binario sigue como estaba.
    set(PES6_HAVE_AAUDIO ON)
    set_source_files_properties(
        "${PES6_PROFILE_DIR}/host/audio_device.cpp"
        PROPERTIES COMPILE_OPTIONS "--target=aarch64-linux-android29")
else()
    # Otro host Android sin toolchain NDK: solo si el compilador apunta a API 26+.
    include(CheckCXXSourceCompiles)
    set(CMAKE_REQUIRED_LIBRARIES aaudio)
    check_cxx_source_compiles("
#include <aaudio/AAudio.h>
int main() {
    AAudioStream *stream = nullptr;
    return static_cast<int>(AAudioStream_write(stream, nullptr, 0, 0));
}
" PES6_AAUDIO_SUPPORTED)
    unset(CMAKE_REQUIRED_LIBRARIES)
    set(PES6_HAVE_AAUDIO ${PES6_AAUDIO_SUPPORTED})
endif()
set(PES6_AUDIO_LIBS "")
if(PES6_HAVE_AAUDIO)
    list(APPEND PES6_AUDIO_LIBS aaudio)
    # Definicion solo para audio_device: no recompilar el corpus AOT.
    set_source_files_properties(
        "${PES6_PROFILE_DIR}/host/audio_device.cpp"
        PROPERTIES COMPILE_DEFINITIONS "PES6_HAVE_AAUDIO=1")
endif()

# El corpus --auto (generated_units.hpp) no necesita resume_stubs.cpp: emite
# todas las instrucciones y despacha dentro de cada unidad. El corpus manual
# (part_*.cpp) si los necesita. Sin corpus, el bootstrap usa el registro vacio.
file(GLOB PES6_MANUAL_AOT CONFIGURE_DEPENDS "${PES6_GENERATED_DIR}/part_*.cpp")
if(PES6_MANUAL_AOT)
    set(PES6_RESUME_SOURCE "${PES6_PROFILE_DIR}/host/resume_stubs.cpp")
else()
    set(PES6_RESUME_SOURCE "${PES6_PROFILE_DIR}/host/resume_auto.cpp")
endif()

if(NOT EXISTS "${PES6_GENERATED_DIR}/generated_registry.cpp")
    message(WARNING
        "perfil pes6 sin corpus generado: ejecuta scripts/generar.sh; se construye "
        "solo el bootstrap para comprobar la cadena de compilacion")
    add_executable(pes6_native "${PES6_PROFILE_DIR}/host/main.cpp"
        "${PES6_PROFILE_DIR}/host/hle_stubs.cpp"
        "${PES6_PROFILE_DIR}/host/bootstrap_stubs.cpp"
        "${PES6_PROFILE_DIR}/host/hle_core.cpp"
        "${PES6_PROFILE_DIR}/host/input.cpp"
        "${PES6_PROFILE_DIR}/host/hle_extra.cpp"
        "${PES6_PROFILE_DIR}/host/avc_decoder.cpp"
        "${PES6_PROFILE_DIR}/host/pmf_demux.cpp"
        "${PES6_PROFILE_DIR}/host/pmf_audio.cpp"
        "${PES6_PROFILE_DIR}/host/vfs.cpp"
        "${PES6_OVL_DIR}/host/overlay_aot_stub.cpp"
        "${PES6_PROFILE_DIR}/host/hle_audio.cpp"
        "${PES6_PROFILE_DIR}/host/audio_device.cpp"
        ${PES6_ATRAC_SOURCES}
        $<TARGET_OBJECTS:pes6_ge_objects>)
    target_include_directories(pes6_native PRIVATE "${PES6_PROFILE_DIR}/host"
        "${PES6_OVL_DIR}/host"
        "${CMAKE_SOURCE_DIR}/src")
    target_link_libraries(pes6_native PRIVATE psprecomp_core ${PES6_AUDIO_LIBS}
        ${PES6_GE_LIBS})
    if(PES6_GE_DEPS)
        add_dependencies(pes6_native ${PES6_GE_DEPS})
    endif()
    return()
endif()

file(GLOB PES6_AOT CONFIGURE_DEPENDS "${PES6_GENERATED_DIR}/*.cpp")

# Corpus AOT de overlays (opcional): profiles/pes6/overlays/generated/<slug>/
file(GLOB PES6_OVL_AOT CONFIGURE_DEPENDS
    "${PES6_OVL_DIR}/generated/*/*.cpp"
    "${PES6_OVL_DIR}/generated/registro_overlays.cpp")
if(EXISTS "${PES6_OVL_DIR}/generated/registro_overlays.cpp")
    list(APPEND PES6_AOT ${PES6_OVL_AOT})
else()
    list(APPEND PES6_AOT "${PES6_OVL_DIR}/host/overlay_aot_stub.cpp")
endif()

add_executable(pes6_native
    "${PES6_PROFILE_DIR}/host/main.cpp"
    "${PES6_PROFILE_DIR}/host/hle_stubs.cpp"
    "${PES6_RESUME_SOURCE}"
    "${PES6_PROFILE_DIR}/host/hle_core.cpp"
    "${PES6_PROFILE_DIR}/host/input.cpp"
    "${PES6_PROFILE_DIR}/host/hle_extra.cpp"
    "${PES6_PROFILE_DIR}/host/avc_decoder.cpp"
    "${PES6_PROFILE_DIR}/host/pmf_demux.cpp"
    "${PES6_PROFILE_DIR}/host/pmf_audio.cpp"
    "${PES6_PROFILE_DIR}/host/vfs.cpp"
    "${PES6_PROFILE_DIR}/host/hle_audio.cpp"
    "${PES6_PROFILE_DIR}/host/audio_device.cpp"
    ${PES6_ATRAC_SOURCES}
    $<TARGET_OBJECTS:pes6_ge_objects>
    ${PES6_AOT})

target_include_directories(pes6_native PRIVATE
    "${PES6_GENERATED_DIR}"
    "${PES6_OVL_DIR}/generated"
    "${PES6_OVL_DIR}/host"
    "${PES6_PROFILE_DIR}/host"
    "${CMAKE_SOURCE_DIR}/src")

target_link_libraries(pes6_native PRIVATE psprecomp_core ${CMAKE_DL_LIBS}
    ${PES6_AUDIO_LIBS} ${PES6_GE_LIBS})
if(PES6_GE_DEPS)
    add_dependencies(pes6_native ${PES6_GE_DEPS})
endif()
if(ANDROID)
    # Renderer del port Android: Vulkan (aun sin ventana en el host de consola).
    target_link_libraries(pes6_native PRIVATE vulkan android log mediandk)
endif()

# En el movil se compila a -O0 (14x mas rapido de compilar). En Android/CI el
# corpus se compila en runners, asi que se usa -O2 por defecto: el codigo AOT
# corre en el Snapdragon y el coste de compilacion no afecta al dispositivo.
set(PES6_AOT_OPT_DEFAULT "-O0")
if(ANDROID)
    set(PES6_AOT_OPT_DEFAULT "-O2")
endif()
set(PES6_AOT_OPT "${PES6_AOT_OPT_DEFAULT}" CACHE STRING
    "Optimizacion del corpus AOT (-O0 local, -O2 en Android/CI)")
if(NOT MSVC)
    set_source_files_properties(${PES6_AOT} PROPERTIES COMPILE_OPTIONS
        "${PES6_AOT_OPT};-g0")
    # resume_stubs.cpp son 161 k lineas generadas (~3.100 trampolines): -O3 tarda
    # mas de 25 min por unidad en el movil, asi que se compila como el corpus.
    set_source_files_properties(
        "${PES6_PROFILE_DIR}/host/resume_stubs.cpp" PROPERTIES COMPILE_OPTIONS
        "${PES6_AOT_OPT};-g0")
endif()

# Unidades calientes con -O2: el audio del juego (hilo At3) ejecuta bucles
# pesados en codigo guest y a -O0 consume ~0,5 ms por despacho. Optimizar solo
# estas unidades cuesta segundos de compilacion y no dispara el build entero.
set(PES6_AOT_FAST_UNITS "99;93;15" CACHE STRING
    "Unidades AOT compiladas con -O2 (indices con dos digitos)")
if(NOT MSVC)
    foreach(unit IN LISTS PES6_AOT_FAST_UNITS)
        set(hot "${PES6_PROFILE_DIR}/generated/generated_unit_00${unit}.cpp")
        if(EXISTS "${hot}")
            set_source_files_properties("${hot}" PROPERTIES COMPILE_OPTIONS
                "-O2;-g0")
        endif()
    endforeach()
endif()

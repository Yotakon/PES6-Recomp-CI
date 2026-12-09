cmake_minimum_required(VERSION 3.20)
project(PES6Recomp CXX)

enable_testing()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Herramientas propias de analisis
add_library(pes6_loader src/loader/image.cpp)
target_include_directories(pes6_loader PUBLIC src)

add_executable(loader_test tools/loader_test.cpp)
target_link_libraries(loader_test PRIVATE pes6_loader)

# Destino Android: el host debe ser arm64 y renderizar con Vulkan.
if(ANDROID)
    message(STATUS "PES6-Recomp: host Android ${ANDROID_ABI}, renderer Vulkan")
endif()

# GE fase G0: analisis de display lists (sin backend de render)
add_executable(ge_list_test tools/ge_list_test.cpp src/ge/ge_list.cpp)
target_include_directories(ge_list_test PRIVATE src)
add_test(NAME ge_list_test COMMAND ge_list_test)

# GE fase G1: decodificador de comandos (una palabra por comando)
add_executable(ge_decode_test tools/ge_decode_test.cpp src/ge/ge_decode.cpp
    src/ge/ge_opcodes.cpp)
target_include_directories(ge_decode_test PRIVATE src)
add_test(NAME ge_decode_test COMMAND ge_decode_test)

# GE fase G1: backend Vulkan offscreen (validacion de ida y vuelta)
set(GE_VULKAN_HINTS)
if(DEFINED ENV{PREFIX})
    list(APPEND GE_VULKAN_HINTS "$ENV{PREFIX}/include" "$ENV{PREFIX}/lib")
endif()
find_path(GE_VULKAN_INCLUDE vulkan/vulkan.h HINTS ${GE_VULKAN_HINTS})
find_library(GE_VULKAN_LIBRARY vulkan HINTS ${GE_VULKAN_HINTS})
# Termux a veces no resuelve find_path con el prefijo del sistema.
if(NOT GE_VULKAN_INCLUDE AND DEFINED ENV{PREFIX}
   AND EXISTS "$ENV{PREFIX}/include/vulkan/vulkan.h")
    set(GE_VULKAN_INCLUDE "$ENV{PREFIX}/include")
endif()
if(NOT GE_VULKAN_LIBRARY AND DEFINED ENV{PREFIX}
   AND EXISTS "$ENV{PREFIX}/lib/libvulkan.so")
    set(GE_VULKAN_LIBRARY "$ENV{PREFIX}/lib/libvulkan.so")
endif()
find_program(GLSLANG_VALIDATOR glslangValidator)
if(GE_VULKAN_INCLUDE AND GE_VULKAN_LIBRARY AND GLSLANG_VALIDATOR)
    set(GE_SHADER_DIR "${CMAKE_CURRENT_BINARY_DIR}/shaders")
    file(MAKE_DIRECTORY "${GE_SHADER_DIR}")
    set(GE_SHADERS)
    foreach(shader quad.vert quad.frag color.vert color.frag ge.vert ge.frag)
        get_filename_component(shader_name "${shader}" NAME)
        set(spv "${GE_SHADER_DIR}/${shader_name}.spv")
        add_custom_command(OUTPUT "${spv}"
            COMMAND ${GLSLANG_VALIDATOR} -V
                    "${CMAKE_CURRENT_SOURCE_DIR}/src/ge/shaders/${shader}"
                    -o "${spv}"
            DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/ge/shaders/${shader}"
            COMMENT "glslang ${shader}")
        list(APPEND GE_SHADERS "${spv}")
    endforeach()
    add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/ge_shaders.hpp"
        COMMAND python3 "${CMAKE_CURRENT_SOURCE_DIR}/tools/spirv_embed.py"
                "${CMAKE_CURRENT_BINARY_DIR}/ge_shaders.hpp"
                kQuadVert=${GE_SHADER_DIR}/quad.vert.spv
                kQuadFrag=${GE_SHADER_DIR}/quad.frag.spv
                kColorVert=${GE_SHADER_DIR}/color.vert.spv
                kColorFrag=${GE_SHADER_DIR}/color.frag.spv
                kGeVert=${GE_SHADER_DIR}/ge.vert.spv
                kGeFrag=${GE_SHADER_DIR}/ge.frag.spv
        DEPENDS ${GE_SHADERS} "${CMAKE_CURRENT_SOURCE_DIR}/tools/spirv_embed.py"
        COMMENT "embebiendo SPIR-V")
    add_executable(ge_vk_smoke tools/ge_vk_smoke.cpp src/ge/ge_vulkan.cpp
        "${CMAKE_CURRENT_BINARY_DIR}/ge_shaders.hpp")
    target_include_directories(ge_vk_smoke PRIVATE src "${CMAKE_CURRENT_BINARY_DIR}"
        "${GE_VULKAN_INCLUDE}")
    target_link_libraries(ge_vk_smoke PRIVATE "${GE_VULKAN_LIBRARY}" ${CMAKE_DL_LIBS})

    add_executable(ge_vk_rects tools/ge_vk_rects.cpp src/ge/ge_vulkan.cpp
        "${CMAKE_CURRENT_BINARY_DIR}/ge_shaders.hpp")
    target_include_directories(ge_vk_rects PRIVATE src "${CMAKE_CURRENT_BINARY_DIR}"
        "${GE_VULKAN_INCLUDE}")
    target_link_libraries(ge_vk_rects PRIVATE "${GE_VULKAN_LIBRARY}" ${CMAKE_DL_LIBS})
    add_test(NAME ge_vk_rects COMMAND ge_vk_rects)

    add_executable(ge_vk_present tools/ge_vk_present.cpp src/ge/ge_vulkan.cpp
        "${CMAKE_CURRENT_BINARY_DIR}/ge_shaders.hpp")
    target_include_directories(ge_vk_present PRIVATE src "${CMAKE_CURRENT_BINARY_DIR}"
        "${GE_VULKAN_INCLUDE}")
    target_link_libraries(ge_vk_present PRIVATE "${GE_VULKAN_LIBRARY}" ${CMAKE_DL_LIBS})
    add_test(NAME ge_vk_present COMMAND ge_vk_present --frames 2)

    add_executable(ge_present_test tools/ge_present_test.cpp src/ge/ge_present.cpp
        src/ge/ge_vulkan.cpp src/ge/ge_gpu_vk.cpp src/ge/ge_raster.cpp src/ge/ge_state.cpp
        src/ge/ge_decode.cpp src/ge/ge_list.cpp src/ge/ge_opcodes.cpp src/ge/ge_formats.cpp
        src/ge/ge_perf.cpp
        "${CMAKE_CURRENT_BINARY_DIR}/ge_shaders.hpp")
    target_include_directories(ge_present_test PRIVATE src
        "${CMAKE_CURRENT_BINARY_DIR}" "${GE_VULKAN_INCLUDE}")
    target_link_libraries(ge_present_test PRIVATE "${GE_VULKAN_LIBRARY}" ${CMAKE_DL_LIBS})
    add_test(NAME ge_present_test COMMAND ge_present_test)

    add_executable(ge_bench_list tools/ge_bench_list.cpp
        src/ge/ge_raster.cpp src/ge/ge_state.cpp src/ge/ge_gpu_vk.cpp
        src/ge/ge_vulkan.cpp src/ge/ge_formats.cpp src/ge/ge_decode.cpp
        src/ge/ge_opcodes.cpp src/ge/ge_list.cpp src/ge/ge_perf.cpp
        "${CMAKE_CURRENT_BINARY_DIR}/ge_shaders.hpp")
    target_include_directories(ge_bench_list PRIVATE src
        "${CMAKE_CURRENT_BINARY_DIR}" "${GE_VULKAN_INCLUDE}")
    target_link_libraries(ge_bench_list PRIVATE "${GE_VULKAN_LIBRARY}" ${CMAKE_DL_LIBS})
endif()

# GE fase G1: formatos de pixel y CLUT
add_executable(ge_formats_test tools/ge_formats_test.cpp src/ge/ge_formats.cpp)
target_include_directories(ge_formats_test PRIVATE src)
add_test(NAME ge_formats_test COMMAND ge_formats_test)

# Relacion de aspecto de la presentacion (fit/fill/stretch)
add_executable(ge_aspect_test tools/ge_aspect_test.cpp)
target_include_directories(ge_aspect_test PRIVATE src)
add_test(NAME ge_aspect_test COMMAND ge_aspect_test)

# Video: decoder AVC (MediaCodec) sobre un PMF real
add_executable(pmf_decode_test tools/pmf_decode_test.cpp
    profiles/pes6/host/avc_decoder.cpp profiles/pes6/host/pmf_demux.cpp)
target_include_directories(pmf_decode_test PRIVATE profiles/pes6/host)
if(ANDROID)
    target_link_libraries(pmf_decode_test PRIVATE mediandk)
endif()
add_test(NAME pmf_decode_test COMMAND pmf_decode_test
    "${CMAKE_CURRENT_SOURCE_DIR}/assets/pes6.pmf" 30)
set_tests_properties(pmf_decode_test PROPERTIES SKIP_RETURN_CODE 77)

# Decodificador ATRAC3+ standalone (FFmpeg via PPSSPP), compartido por las
# pruebas de audio.
set(AT3_STANDALONE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/at3_standalone")

# Audio del PMF (ATRAC3+): bloques, duracion y estereo real
add_executable(pmf_audio_test tools/pmf_audio_test.cpp
    profiles/pes6/host/pmf_demux.cpp profiles/pes6/host/pmf_audio.cpp
    profiles/pes6/host/atrac_decoder.cpp
    "${AT3_STANDALONE_DIR}/atrac3plus.cpp"
    "${AT3_STANDALONE_DIR}/atrac3plusdec.cpp"
    "${AT3_STANDALONE_DIR}/atrac3plusdsp.cpp"
    "${AT3_STANDALONE_DIR}/atrac.cpp"
    "${AT3_STANDALONE_DIR}/atrac3.cpp"
    "${AT3_STANDALONE_DIR}/compat.cpp"
    "${AT3_STANDALONE_DIR}/fft.cpp"
    "${AT3_STANDALONE_DIR}/get_bits.cpp"
    "${AT3_STANDALONE_DIR}/mem.cpp")
target_include_directories(pmf_audio_test PRIVATE profiles/pes6/host
    "${AT3_STANDALONE_DIR}")
add_test(NAME pmf_audio_test COMMAND pmf_audio_test
    "${CMAKE_CURRENT_SOURCE_DIR}/assets/pes6.pmf")

# Audio: decodificador ATRAC3+ contra un AFS real (0_sound.afs)
add_executable(atrac_test tools/atrac_test.cpp
    profiles/pes6/host/atrac_decoder.cpp
    "${AT3_STANDALONE_DIR}/atrac3plus.cpp"
    "${AT3_STANDALONE_DIR}/atrac3plusdec.cpp"
    "${AT3_STANDALONE_DIR}/atrac3plusdsp.cpp"
    "${AT3_STANDALONE_DIR}/atrac.cpp"
    "${AT3_STANDALONE_DIR}/atrac3.cpp"
    "${AT3_STANDALONE_DIR}/compat.cpp"
    "${AT3_STANDALONE_DIR}/fft.cpp"
    "${AT3_STANDALONE_DIR}/get_bits.cpp"
    "${AT3_STANDALONE_DIR}/mem.cpp")
target_include_directories(atrac_test PRIVATE profiles/pes6/host
    "${AT3_STANDALONE_DIR}")
add_test(NAME atrac_test COMMAND atrac_test
    "${CMAKE_CURRENT_SOURCE_DIR}/assets/0_sound.afs" 0 4)

# GE fase G1: catalogo de opcodes (tamano y papel)
# Replay offline de un frame capturado del oraculo
add_executable(ge_replay_frame tools/ge_replay_frame.cpp
    src/ge/ge_raster.cpp src/ge/ge_state.cpp src/ge/ge_decode.cpp
    src/ge/ge_opcodes.cpp src/ge/ge_list.cpp src/ge/ge_formats.cpp)
target_include_directories(ge_replay_frame PRIVATE src)
if(GE_VULKAN_INCLUDE AND GE_VULKAN_LIBRARY AND GLSLANG_VALIDATOR)
    target_sources(ge_replay_frame PRIVATE src/ge/ge_gpu_vk.cpp src/ge/ge_vulkan.cpp
        src/ge/ge_perf.cpp "${CMAKE_CURRENT_BINARY_DIR}/ge_shaders.hpp")
    target_include_directories(ge_replay_frame PRIVATE "${CMAKE_CURRENT_BINARY_DIR}"
        "${GE_VULKAN_INCLUDE}")
    target_link_libraries(ge_replay_frame PRIVATE "${GE_VULKAN_LIBRARY}" ${CMAKE_DL_LIBS})
    target_compile_definitions(ge_replay_frame PRIVATE PES6_HAVE_VULKAN=1)
endif()

# Banco de acceso a memoria del AOT (fastmem vs puntero crudo)
add_executable(mem_bench tools/mem_bench.cpp
    third_party/PSPRecomp/src/guest_memory.cpp)
target_include_directories(mem_bench PRIVATE third_party/PSPRecomp/include)

add_executable(ge_opcodes_test tools/ge_opcodes_test.cpp src/ge/ge_opcodes.cpp
    src/ge/ge_decode.cpp)
target_include_directories(ge_opcodes_test PRIVATE src)
add_test(NAME ge_opcodes_test COMMAND ge_opcodes_test)

# Perfil nativo sobre PSPRecomp (MIT, fijado en third_party/PSPRecomp)
option(PES6_BUILD_PROFILE "Compilar el perfil pes6 sobre PSPRecomp" ON)
if(PES6_BUILD_PROFILE)
    set(PSPRECOMP_PROFILE "" CACHE STRING "perfil del framework; el nuestro se anade aparte" FORCE)
    set(PSPRECOMP_BUILD_TESTS OFF CACHE BOOL "tests del framework" FORCE)
    add_subdirectory(third_party/PSPRecomp psprecomp)
    add_subdirectory(profiles/pes6 pes6)
endif()

cmake_minimum_required(VERSION 3.22)
project(pes6recomp_jni LANGUAGES C CXX)

# Gradle compila release como RelWithDebInfo (-O2 -g). El corpus AOT y SDL3
# generan cientos de MB de simbolos: quitarlos aqui (la .so se strippea
# tambien) es lo que mantiene el APK por debajo de ~150 MB.
if(CMAKE_BUILD_TYPE STREQUAL "RelWithDebInfo")
    set(CMAKE_C_FLAGS_RELWITHDEBINFO "-O2 -DNDEBUG")
    set(CMAKE_CXX_FLAGS_RELWITHDEBINFO "-O2 -DNDEBUG")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# android/app/src/main/cpp -> raiz del repositorio
set(PSPRECOMP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../../../third_party/PSPRecomp")
set(PES6_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../../../..")
set(PES6_PROFILE_DIR "${PES6_ROOT}/profiles/pes6")
set(PES6_GENERATED_DIR "${PES6_PROFILE_DIR}/generated")
set(PES6_OVL_DIR "${PES6_PROFILE_DIR}/overlays")
if(NOT EXISTS "${PSPRECOMP_DIR}/CMakeLists.txt")
    message(FATAL_ERROR "No se encuentra third_party/PSPRecomp en ${PSPRECOMP_DIR}")
endif()

# ---------------------------------------------------------------------------
# Runtime del framework .
# ---------------------------------------------------------------------------
add_library(psprecomp_android STATIC
    ${PSPRECOMP_DIR}/src/decoder.cpp
    ${PSPRECOMP_DIR}/src/deflate.cpp
    ${PSPRECOMP_DIR}/src/elf32.cpp
    ${PSPRECOMP_DIR}/src/guest_memory.cpp
    ${PSPRECOMP_DIR}/src/nid_registry.cpp
    ${PSPRECOMP_DIR}/src/program_analysis.cpp
    ${PSPRECOMP_DIR}/src/runtime.cpp
    ${PSPRECOMP_DIR}/src/sha256.cpp
)
set_target_properties(psprecomp_android PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(psprecomp_android PUBLIC "${PSPRECOMP_DIR}/include")
target_compile_options(psprecomp_android PRIVATE -fexceptions)

# ---------------------------------------------------------------------------
# SDL3 (version fijada por URL + SHA256; sin submodulo ni paquete del sistema).
# ---------------------------------------------------------------------------
include(FetchContent)
set(SDL_SHARED ON CACHE BOOL "" FORCE)
set(SDL_STATIC OFF CACHE BOOL "" FORCE)
set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
set(SDL_TESTS OFF CACHE BOOL "" FORCE)
set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SDL_INSTALL OFF CACHE BOOL "" FORCE)
set(SDL_INSTALL_TESTS OFF CACHE BOOL "" FORCE)
set(SDL_DISABLE_INSTALL ON CACHE BOOL "" FORCE)
set(SDL_ANDROID_JAR OFF CACHE BOOL "" FORCE)
FetchContent_Declare(SDL3
    URL https://github.com/libsdl-org/SDL/releases/download/release-3.4.22/SDL3-3.4.22.tar.gz
    URL_HASH SHA256=60311d7eb782ba4db8dcf29c01c25e04071973a464a31dd96016dcdbe3ec9427
)
FetchContent_MakeAvailable(SDL3)

# ---------------------------------------------------------------------------
# Shaders GE -> SPIR-V embebido. Se generan en el build (glslang del CI).
# ---------------------------------------------------------------------------
find_program(GLSLANG_VALIDATOR glslangValidator)
if(NOT GLSLANG_VALIDATOR)
    message(FATAL_ERROR
        "Falta glslangValidator (paquete glslang-tools): se necesita para "
        "compilar los shaders del Presenter Vulkan en el APK")
endif()
set(PES6_SHADER_OUT "${CMAKE_CURRENT_BINARY_DIR}/ge_shaders")
file(MAKE_DIRECTORY "${PES6_SHADER_OUT}")
set(PES6_SHADER_SPV)
foreach(shader quad.vert quad.frag color.vert color.frag ge.vert ge.frag)
    get_filename_component(shader_name "${shader}" NAME)
    set(spv "${PES6_SHADER_OUT}/${shader_name}.spv")
    add_custom_command(OUTPUT "${spv}"
        COMMAND "${GLSLANG_VALIDATOR}" -V
                "${PES6_ROOT}/src/ge/shaders/${shader}" -o "${spv}"
        DEPENDS "${PES6_ROOT}/src/ge/shaders/${shader}"
        COMMENT "glslang ${shader}")
    list(APPEND PES6_SHADER_SPV "${spv}")
endforeach()
set(PES6_SHADER_HPP "${CMAKE_CURRENT_BINARY_DIR}/ge_shaders.hpp")
add_custom_command(OUTPUT "${PES6_SHADER_HPP}"
    COMMAND python3 "${PES6_ROOT}/tools/spirv_embed.py" "${PES6_SHADER_HPP}"
            kQuadVert=${PES6_SHADER_OUT}/quad.vert.spv
            kQuadFrag=${PES6_SHADER_OUT}/quad.frag.spv
            kColorVert=${PES6_SHADER_OUT}/color.vert.spv
            kColorFrag=${PES6_SHADER_OUT}/color.frag.spv
            kGeVert=${PES6_SHADER_OUT}/ge.vert.spv
            kGeFrag=${PES6_SHADER_OUT}/ge.frag.spv
    DEPENDS ${PES6_SHADER_SPV} "${PES6_ROOT}/tools/spirv_embed.py"
    COMMENT "embebiendo SPIR-V")
add_custom_target(pes6_android_shaders DEPENDS "${PES6_SHADER_HPP}")

# ---------------------------------------------------------------------------
# Juego: corpus AOT (si el CI lo ha descomprimido) + host SDL3.
# ---------------------------------------------------------------------------
if(EXISTS "${PES6_GENERATED_DIR}/generated_registry.cpp")
    file(GLOB PES6_AOT CONFIGURE_DEPENDS "${PES6_GENERATED_DIR}/*.cpp")
    file(GLOB PES6_MANUAL_AOT CONFIGURE_DEPENDS
        "${PES6_GENERATED_DIR}/part_*.cpp")
    if(PES6_MANUAL_AOT)
        set(PES6_RESUME "${PES6_PROFILE_DIR}/host/resume_stubs.cpp")
    else()
        set(PES6_RESUME "${PES6_PROFILE_DIR}/host/resume_auto.cpp")
    endif()
    set(PES6_ANDROID_HAS_GAME 1)
    message(STATUS "APK: corpus AOT encontrado (${PES6_GENERATED_DIR})")
else()
    set(PES6_AOT "${PES6_PROFILE_DIR}/host/bootstrap_stubs.cpp")
    set(PES6_RESUME "")
    set(PES6_ANDROID_HAS_GAME 0)
    message(WARNING
        "APK sin corpus AOT: se compila el host/shell de juego. Para un APK "
        "jugable, descomprime generated.zip del release `corpus` en "
        "profiles/pes6/generated antes de Gradle")
endif()

if(EXISTS "${PES6_OVL_DIR}/generated/registro_overlays.cpp")
    file(GLOB PES6_OVL_AOT CONFIGURE_DEPENDS
        "${PES6_OVL_DIR}/generated/*/*.cpp"
        "${PES6_OVL_DIR}/generated/registro_overlays.cpp")
else()
    set(PES6_OVL_AOT "${PES6_OVL_DIR}/host/overlay_aot_stub.cpp")
endif()

set(PES6_ATRAC_DIR "${PES6_ROOT}/third_party/at3_standalone")
set(PES6_PLAY_SOURCES
    ${PES6_PROFILE_DIR}/host/play.cpp
    ${PES6_PROFILE_DIR}/host/input.cpp
    ${PES6_PROFILE_DIR}/host/hle_stubs.cpp
    ${PES6_PROFILE_DIR}/host/hle_core.cpp
    ${PES6_PROFILE_DIR}/host/hle_extra.cpp
    ${PES6_PROFILE_DIR}/host/avc_decoder.cpp
    ${PES6_PROFILE_DIR}/host/pmf_demux.cpp
    ${PES6_PROFILE_DIR}/host/pmf_audio.cpp
    ${PES6_PROFILE_DIR}/host/vfs.cpp
    ${PES6_PROFILE_DIR}/host/ge_hle.cpp
    ${PES6_PROFILE_DIR}/host/hle_audio.cpp
    ${PES6_PROFILE_DIR}/host/audio_device.cpp
    ${PES6_PROFILE_DIR}/host/atrac_decoder.cpp
    ${PES6_ATRAC_DIR}/atrac3plus.cpp
    ${PES6_ATRAC_DIR}/atrac3plusdec.cpp
    ${PES6_ATRAC_DIR}/atrac3plusdsp.cpp
    ${PES6_ATRAC_DIR}/atrac.cpp
    ${PES6_ATRAC_DIR}/atrac3.cpp
    ${PES6_ATRAC_DIR}/compat.cpp
    ${PES6_ATRAC_DIR}/fft.cpp
    ${PES6_ATRAC_DIR}/get_bits.cpp
    ${PES6_ATRAC_DIR}/mem.cpp
    ${PES6_ROOT}/src/ge/ge_list.cpp
    ${PES6_ROOT}/src/ge/ge_decode.cpp
    ${PES6_ROOT}/src/ge/ge_state.cpp
    ${PES6_ROOT}/src/ge/ge_raster.cpp
    ${PES6_ROOT}/src/ge/ge_opcodes.cpp
    ${PES6_ROOT}/src/ge/ge_formats.cpp
    ${PES6_ROOT}/src/ge/ge_vulkan.cpp
    ${PES6_ROOT}/src/ge/ge_gpu_vk.cpp
    ${PES6_ROOT}/src/ge/ge_present.cpp
    ${PES6_ROOT}/src/ge/ge_perf.cpp
    ${PES6_OVL_AOT}
    ${PES6_AOT}
    ${PES6_RESUME}
    "${PES6_SHADER_HPP}"
)

add_library(pes6play SHARED ${PES6_PLAY_SOURCES})
add_dependencies(pes6play pes6_android_shaders)
target_include_directories(pes6play PRIVATE
    "${PES6_ROOT}/src"
    "${PES6_PROFILE_DIR}/host"
    "${PES6_GENERATED_DIR}"
    "${PES6_OVL_DIR}/generated"
    "${PES6_OVL_DIR}/host"
    "${CMAKE_CURRENT_BINARY_DIR}")
target_compile_definitions(pes6play PRIVATE
    PES6_HAVE_VULKAN=1
    PES6_HAVE_AAUDIO=1
    PES6_ANDROID_HAS_GAME=${PES6_ANDROID_HAS_GAME}
    VK_USE_PLATFORM_ANDROID_KHR=1)
target_compile_options(pes6play PRIVATE -fexceptions -Wno-unused-parameter)
target_link_libraries(pes6play PRIVATE
    psprecomp_android
    SDL3::SDL3-shared
    android
    log
    vulkan
    aaudio
    mediandk
    dl)

# El corpus AOT es enorme. -O0 compila en minutos; -O1 global NO termina ni en
# 150 min en el runner (probado), asi que se queda -O0 y -O2 solo en las
# unidades calientes de la lista. El resto, por perfil.
set(PES6_AOT_OPT "-O1" CACHE STRING "Optimizacion del corpus AOT del APK")
if(PES6_ANDROID_HAS_GAME)
    set_source_files_properties(${PES6_AOT} PROPERTIES COMPILE_OPTIONS
        "${PES6_AOT_OPT};-g0")
    # Los overlays (69 unidades, game.ovl con 12.000 funciones) tambien van a
    # -O0 -g0: Gradle compila en RelWithDebInfo (-O2 -g) y sin esto el build
    # no termina en el runner.
    if(PES6_OVL_AOT)
        # Overlays a -O0: a -O1 las unidades de 128 KB no compilan en el runner.
        # Volveran a -O1 cuando cada unidad sea una funcion.
        set_source_files_properties(${PES6_OVL_AOT} PROPERTIES COMPILE_OPTIONS
            "${PES6_AOT_OPT};-g0")
    endif()
    set_source_files_properties(
        "${PES6_PROFILE_DIR}/host/resume_stubs.cpp" PROPERTIES COMPILE_OPTIONS
        "${PES6_AOT_OPT};-g0")
    foreach(unit IN ITEMS 99 93 15)
        set(hot "${PES6_GENERATED_DIR}/generated_unit_00${unit}.cpp")
        if(EXISTS "${hot}")
            set_source_files_properties("${hot}" PROPERTIES COMPILE_OPTIONS
                "-O2;-g0")
        endif()
    endforeach()
endif()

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
add_executable(ge_decode_test tools/ge_decode_test.cpp src/ge/ge_decode.cpp)
target_include_directories(ge_decode_test PRIVATE src)
add_test(NAME ge_decode_test COMMAND ge_decode_test)

# Perfil nativo sobre PSPRecomp (MIT, fijado en third_party/PSPRecomp)
option(PES6_BUILD_PROFILE "Compilar el perfil pes6 sobre PSPRecomp" ON)
if(PES6_BUILD_PROFILE)
    set(PSPRECOMP_PROFILE "" CACHE STRING "perfil del framework; el nuestro se anade aparte" FORCE)
    set(PSPRECOMP_BUILD_TESTS OFF CACHE BOOL "tests del framework" FORCE)
    add_subdirectory(third_party/PSPRecomp psprecomp)
    add_subdirectory(profiles/pes6 pes6)
endif()

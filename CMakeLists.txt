cmake_minimum_required(VERSION 3.20)
project(PES6Recomp CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Herramientas propias de analisis
add_library(pes6_loader src/loader/image.cpp)
target_include_directories(pes6_loader PUBLIC src)

add_executable(loader_test tools/loader_test.cpp)
target_link_libraries(loader_test PRIVATE pes6_loader)

# Perfil nativo sobre PSPRecomp (MIT, fijado en third_party/PSPRecomp)
option(PES6_BUILD_PROFILE "Compilar el perfil pes6 sobre PSPRecomp" ON)
if(PES6_BUILD_PROFILE)
    set(PSPRECOMP_PROFILE "" CACHE STRING "perfil del framework; el nuestro se anade aparte" FORCE)
    set(PSPRECOMP_BUILD_TESTS OFF CACHE BOOL "tests del framework" FORCE)
    add_subdirectory(third_party/PSPRecomp psprecomp)
    add_subdirectory(profiles/pes6 pes6)
endif()

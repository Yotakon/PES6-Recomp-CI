cmake_minimum_required(VERSION 3.22)
project(pes6recomp_jni LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# android/app/src/main/cpp -> raiz del repositorio
set(PSPRECOMP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../../../third_party/PSPRecomp")
if(NOT EXISTS "${PSPRECOMP_DIR}/CMakeLists.txt")
    message(FATAL_ERROR "No se encuentra third_party/PSPRecomp en ${PSPRECOMP_DIR}")
endif()

add_library(pes6recomp SHARED
    jni_builder.cpp
    ${PSPRECOMP_DIR}/src/decoder.cpp
    ${PSPRECOMP_DIR}/src/deflate.cpp
    ${PSPRECOMP_DIR}/src/elf32.cpp
    ${PSPRECOMP_DIR}/src/guest_memory.cpp
    ${PSPRECOMP_DIR}/src/nid_registry.cpp
    ${PSPRECOMP_DIR}/src/program_analysis.cpp
    ${PSPRECOMP_DIR}/src/runtime.cpp
    ${PSPRECOMP_DIR}/src/sha256.cpp
    ${PSPRECOMP_DIR}/tools/codegen_main.cpp
)

target_include_directories(pes6recomp PRIVATE "${PSPRECOMP_DIR}/include")

# El generador define main() en codegen_main.cpp. Se renombra para poder
# llamarlo desde JNI sin conflicto con el main del proceso Android.
set_source_files_properties("${PSPRECOMP_DIR}/tools/codegen_main.cpp"
    PROPERTIES COMPILE_DEFINITIONS "main=psprecomp_codegen_main")

target_compile_options(pes6recomp PRIVATE -fexceptions -Wall -Wextra)
target_link_libraries(pes6recomp PRIVATE log)

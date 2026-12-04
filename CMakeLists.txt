cmake_minimum_required(VERSION 3.20)
project(pes6recomp CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_library(pes6_loader src/loader/image.cpp)
target_include_directories(pes6_loader PUBLIC src)

add_executable(loader_test tools/loader_test.cpp)
target_link_libraries(loader_test PRIVATE pes6_loader)

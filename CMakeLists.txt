cmake_minimum_required(VERSION 3.24)

# Boost is found through the configuration files it installs.
if(POLICY CMP0167)
    cmake_policy(SET CMP0167 NEW)
endif()

project(Nukleus VERSION 0.7.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(NUKLEUS_BUILD_QT_SDK "Build the frozen Qt SDK, for applications that still use it" OFF)

include(GNUInstallDirs)
include(CTest)

# The warnings every target of the repository is built with.
add_library(nukleus-warnings INTERFACE)
target_compile_options(nukleus-warnings INTERFACE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall;-Wextra;-Wpedantic>
    $<$<CXX_COMPILER_ID:MSVC>:/W4;/utf-8>
)

add_subdirectory(src)
add_subdirectory(tests)

cmake_minimum_required(VERSION 3.21)

project(Sonica
    VERSION 0.1.0
    DESCRIPTION "Sonica C++: one C++ engine for the Sonica music player on every platform"
    LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# What to build. The web build plays through an AudioWorklet instead of miniaudio.
if(EMSCRIPTEN)
    set(_sonica_output_default OFF)
else()
    set(_sonica_output_default ON)
endif()
if(ANDROID OR IOS OR EMSCRIPTEN)
    set(_sonica_tools_default OFF)
else()
    set(_sonica_tools_default ON)
endif()
option(SONICA_WITH_FFMPEG "Decode songs with FFmpeg" ON)
option(SONICA_WITH_OUTPUT "Play sound through miniaudio" ${_sonica_output_default})
option(SONICA_BUILD_TESTS "Build the tests" ON)
option(SONICA_BUILD_TOOLS "Build the command-line tools (sonica-play)" ${_sonica_tools_default})

add_subdirectory(engine)

if(SONICA_BUILD_TOOLS)
    add_subdirectory(tools/sonica-play)
endif()

if(ANDROID)
    add_subdirectory(apps/android)
elseif(EMSCRIPTEN)
    add_subdirectory(apps/web)
endif()

if(SONICA_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

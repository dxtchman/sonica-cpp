# What the Android app's Gradle build points at (externalNativeBuild { cmake { path = ".../apps/android/gradle/CMakeLists.txt" } }).
#
# Gradle runs CMake once per ABI. This file picks that ABI's FFmpeg, then builds the whole repository with the
# tests and tools off, which for Android means the engine plus libsonica.so (apps/android/CMakeLists.txt).
#
#   -DSONICA_FFMPEG_DIR=<dir>   the folder holding cmake/ffmpeg/build-ffmpeg.sh's outputs, one per ABI:
#                               ffmpeg-android-arm64, ffmpeg-android-x86_64, ffmpeg-android-armv7
#   -DFFMPEG_ROOT=<dir>         or one FFmpeg folder outright (only right when Gradle builds a single ABI)
#   -DSONICA_WITH_FFMPEG=OFF    or no FFmpeg at all (the sound chain still works; probe() says there is no decoder)
cmake_minimum_required(VERSION 3.21)
project(SonicaAndroid LANGUAGES C CXX)

set(SONICA_FFMPEG_DIR "" CACHE PATH "Folder with ffmpeg-android-<arch> builds from cmake/ffmpeg/build-ffmpeg.sh")
if(NOT FFMPEG_ROOT AND SONICA_FFMPEG_DIR)
    if(ANDROID_ABI STREQUAL "arm64-v8a")
        set(_sonica_ff android-arm64)
    elseif(ANDROID_ABI STREQUAL "x86_64")
        set(_sonica_ff android-x86_64)
    elseif(ANDROID_ABI STREQUAL "armeabi-v7a")
        set(_sonica_ff android-armv7)
    else()
        message(FATAL_ERROR "No FFmpeg build for Android ABI '${ANDROID_ABI}'")
    endif()
    set(FFMPEG_ROOT "${SONICA_FFMPEG_DIR}/ffmpeg-${_sonica_ff}" CACHE PATH "FFmpeg install folder (include/ and lib/)" FORCE)
endif()

set(SONICA_BUILD_TESTS OFF CACHE BOOL "Build the tests" FORCE)
set(SONICA_BUILD_TOOLS OFF CACHE BOOL "Build the command-line tools" FORCE)
add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../../.." sonica)

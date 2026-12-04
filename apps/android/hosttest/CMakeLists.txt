# libsonica built for the computer's own JVM, so HostJniTest.kt can check the JNI layer without a phone.
# run.sh configures this; JAVA_HOME picks the JDK whose jni.h is used.
cmake_minimum_required(VERSION 3.21)
project(SonicaJniHostTest LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

get_filename_component(SONICA_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)
list(APPEND CMAKE_MODULE_PATH "${SONICA_ROOT}/cmake")

# The engine as the phone gets it, minus the sound output (the JVM test never plays anything).
option(SONICA_WITH_FFMPEG "Decode songs with FFmpeg (pkg-config, or FFMPEG_ROOT)" ON)
set(SONICA_WITH_OUTPUT OFF)
add_subdirectory("${SONICA_ROOT}/engine" engine)
add_subdirectory("${SONICA_ROOT}/apps/android" android)

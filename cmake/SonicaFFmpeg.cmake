# Finds FFmpeg's avformat, avcodec, swresample and avutil and makes the target sonica::ffmpeg.
#
#   -DFFMPEG_ROOT=<dir>   a folder with include/ and lib/: Sonica's own small audio-only build
#                         (cmake/ffmpeg/build-ffmpeg.sh, used for Android, iPhone, the web and the Mac), or vcpkg's
#                         installed/<triplet> on Windows
#   otherwise             pkg-config (Linux distributions, Homebrew)

if(TARGET sonica::ffmpeg)
    return()
endif()

set(_sonica_ff_libs avformat avcodec swresample avutil)
set(FFMPEG_ROOT "${FFMPEG_ROOT}" CACHE PATH "FFmpeg install folder (include/ and lib/)")

# Another FFMPEG_ROOT than last time: forget what was found in the old one.
if(NOT "${FFMPEG_ROOT}" STREQUAL "${_SONICA_FFMPEG_LAST_ROOT}")
    unset(SONICA_FFMPEG_INCLUDE CACHE)
    foreach(lib IN LISTS _sonica_ff_libs)
        unset(SONICA_FFMPEG_${lib} CACHE)
    endforeach()
    set(_SONICA_FFMPEG_LAST_ROOT "${FFMPEG_ROOT}" CACHE INTERNAL "")
endif()

if(CMAKE_CROSSCOMPILING AND NOT FFMPEG_ROOT)
    message(FATAL_ERROR "Cross-compiling: pass -DFFMPEG_ROOT=<FFmpeg built for this platform> (cmake/ffmpeg/build-ffmpeg.sh), "
                        "or -DSONICA_WITH_FFMPEG=OFF. pkg-config would find this computer's own FFmpeg.")
endif()

if(FFMPEG_ROOT)
    find_path(SONICA_FFMPEG_INCLUDE libavformat/avformat.h PATHS "${FFMPEG_ROOT}/include" NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH)
    if(NOT SONICA_FFMPEG_INCLUDE)
        message(FATAL_ERROR "No FFmpeg headers under ${FFMPEG_ROOT}/include")
    endif()
    add_library(sonica_ffmpeg INTERFACE)
    target_include_directories(sonica_ffmpeg SYSTEM INTERFACE "${SONICA_FFMPEG_INCLUDE}")
    foreach(lib IN LISTS _sonica_ff_libs)
        find_library(SONICA_FFMPEG_${lib} NAMES ${lib} lib${lib} PATHS "${FFMPEG_ROOT}/lib" NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH)
        if(NOT SONICA_FFMPEG_${lib})
            message(FATAL_ERROR "No ${lib} library under ${FFMPEG_ROOT}/lib")
        endif()
        target_link_libraries(sonica_ffmpeg INTERFACE "${SONICA_FFMPEG_${lib}}")
    endforeach()
    # A static FFmpeg needs what it uses from the system.
    if(NOT WIN32)
        find_package(Threads)
        if(Threads_FOUND)
            target_link_libraries(sonica_ffmpeg INTERFACE Threads::Threads)
        endif()
        if(NOT APPLE AND NOT EMSCRIPTEN)
            target_link_libraries(sonica_ffmpeg INTERFACE m)
        endif()
    endif()
    add_library(sonica::ffmpeg ALIAS sonica_ffmpeg)
    message(STATUS "FFmpeg: ${FFMPEG_ROOT}")
else()
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(SONICA_FFMPEG REQUIRED IMPORTED_TARGET libavformat libavcodec libswresample libavutil)
    add_library(sonica_ffmpeg INTERFACE)
    target_link_libraries(sonica_ffmpeg INTERFACE PkgConfig::SONICA_FFMPEG)
    add_library(sonica::ffmpeg ALIAS sonica_ffmpeg)
    message(STATUS "FFmpeg (pkg-config): avformat ${SONICA_FFMPEG_libavformat_VERSION}, avcodec ${SONICA_FFMPEG_libavcodec_VERSION}")
endif()

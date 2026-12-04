# The Sonica engine: the same C++ on every platform.
#
#   sonica_dsp     the sound chain (EQ, guard, limiter, stereo, Automix effects), resampler, dither: plain C++,
#                  no dependencies, builds everywhere
#   sonica_engine  sonica_dsp + decoding (FFmpeg) + sound output (miniaudio) + the player

# Identical sound everywhere: no fused multiply-adds (ARM and newer x86 would otherwise round differently from
# each other and from the Kotlin original), no fast-math reordering, SSE2 maths on 32-bit x86.
add_library(sonica_strict_fp INTERFACE)
add_library(sonica::strict_fp ALIAS sonica_strict_fp)
if(MSVC)
    target_compile_options(sonica_strict_fp INTERFACE /fp:precise)
else()
    target_compile_options(sonica_strict_fp INTERFACE -ffp-contract=off -fno-fast-math)
    if(NOT EMSCRIPTEN AND CMAKE_SIZEOF_VOID_P EQUAL 4 AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(i.86|x86)$")
        target_compile_options(sonica_strict_fp INTERFACE -msse2 -mfpmath=sse)
    endif()
endif()

add_library(sonica_warnings INTERFACE)
if(MSVC)
    target_compile_options(sonica_warnings INTERFACE /W4 /permissive-)
else()
    target_compile_options(sonica_warnings INTERFACE -Wall -Wextra -Wshadow -Wno-unused-parameter)
endif()

add_library(sonica_dsp STATIC
    src/dsp/biquad.cpp
    src/dsp/eq_math.cpp
    src/dsp/sound_chain.cpp
    src/dsp/resampler.cpp
    src/c_api.cpp
)
add_library(sonica::dsp ALIAS sonica_dsp)
target_include_directories(sonica_dsp PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_features(sonica_dsp PUBLIC cxx_std_20)
target_link_libraries(sonica_dsp PUBLIC sonica_strict_fp PRIVATE sonica_warnings)
set_target_properties(sonica_dsp PROPERTIES POSITION_INDEPENDENT_CODE ON)

add_library(sonica_engine STATIC
    src/engine_info.cpp
)
add_library(sonica::engine ALIAS sonica_engine)
target_link_libraries(sonica_engine PUBLIC sonica_dsp PRIVATE sonica_warnings)
set_target_properties(sonica_engine PROPERTIES POSITION_INDEPENDENT_CODE ON)

if(SONICA_WITH_FFMPEG)
    include(SonicaFFmpeg)
    target_sources(sonica_engine PRIVATE src/decode/ffmpeg_decoder.cpp)
    target_link_libraries(sonica_engine PUBLIC sonica::ffmpeg)
    target_compile_definitions(sonica_engine PUBLIC SONICA_HAS_FFMPEG=1)
endif()

if(SONICA_WITH_OUTPUT)
    find_package(Threads REQUIRED)
    if(IOS)
        # On the iPhone miniaudio must be built as Objective-C (it talks to AVAudioSession).
        enable_language(OBJC)
        target_sources(sonica_engine PRIVATE src/output/miniaudio_impl.m src/output/audio_output.cpp)
    else()
        target_sources(sonica_engine PRIVATE src/output/miniaudio_impl.c src/output/audio_output.cpp)
    endif()
    target_include_directories(sonica_engine PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/third_party/miniaudio)
    target_link_libraries(sonica_engine PUBLIC Threads::Threads ${CMAKE_DL_LIBS})
    target_compile_definitions(sonica_engine PUBLIC SONICA_HAS_OUTPUT=1)
    if(APPLE)
        target_link_libraries(sonica_engine PUBLIC "-framework CoreFoundation" "-framework CoreAudio" "-framework AudioToolbox")
        if(IOS)
            target_link_libraries(sonica_engine PUBLIC "-framework AVFoundation" "-framework Foundation")
        endif()
    elseif(ANDROID)
        # miniaudio opens AAudio (Android 8.1+) or OpenSL ES at run time.
        target_link_libraries(sonica_engine PUBLIC log)
    elseif(UNIX AND NOT EMSCRIPTEN)
        target_link_libraries(sonica_engine PUBLIC m)
    endif()
endif()

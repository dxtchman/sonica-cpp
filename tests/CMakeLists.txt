# The C++ sound code against the Kotlin original's results (tests/golden).
add_executable(sonica_dsp_golden_test dsp_golden_test.cpp)
target_link_libraries(sonica_dsp_golden_test PRIVATE sonica::dsp)
# The chain recovers from broken samples and settings.
add_executable(sonica_chain_robustness_test chain_robustness_test.cpp)
target_link_libraries(sonica_chain_robustness_test PRIVATE sonica::dsp)
if(NOT CMAKE_CROSSCOMPILING)
    add_test(NAME chain_robustness COMMAND sonica_chain_robustness_test)
elseif(EMSCRIPTEN)
    add_test(NAME chain_robustness COMMAND ${CMAKE_CROSSCOMPILING_EMULATOR} $<TARGET_FILE:sonica_chain_robustness_test>)
endif()
if(EMSCRIPTEN)
    # Under Node, reading the real files from disk. The Emscripten toolchain file sets emsdk's own Node as the
    # emulator; plain "node" from the PATH otherwise.
    set(SONICA_NODE ${CMAKE_CROSSCOMPILING_EMULATOR})
    if(NOT SONICA_NODE)
        set(SONICA_NODE node)
    endif()
    target_link_options(sonica_dsp_golden_test PRIVATE -sNODERAWFS=1 -sALLOW_MEMORY_GROWTH=1 -sEXIT_RUNTIME=1)
    add_test(NAME dsp_golden COMMAND ${SONICA_NODE} $<TARGET_FILE:sonica_dsp_golden_test> ${CMAKE_CURRENT_SOURCE_DIR}/golden)

    # The web build (apps/web): the real AudioWorklet with sonica-dsp.wasm against the Kotlin golden outputs.
    if(TARGET sonica_dsp_wasm)
        add_test(NAME web_worklet_golden
            COMMAND ${SONICA_NODE} ${PROJECT_SOURCE_DIR}/apps/web/test/worklet_golden_test.mjs
                    $<TARGET_FILE:sonica_dsp_wasm> ${CMAKE_CURRENT_SOURCE_DIR}/golden
                    ${PROJECT_SOURCE_DIR}/apps/web/sonica-worklet.js)
    endif()
    # The full engine module starts, and decodes when it has FFmpeg.
    if(TARGET sonica_engine_wasm)
        if(SONICA_WITH_FFMPEG)
            set(_sonica_web_ffmpeg 1)
        else()
            set(_sonica_web_ffmpeg 0)
        endif()
        add_test(NAME web_engine
            COMMAND ${SONICA_NODE} ${PROJECT_SOURCE_DIR}/apps/web/test/engine_smoke_test.mjs
                    $<TARGET_FILE:sonica_engine_wasm> ${_sonica_web_ffmpeg})
    endif()
    # The FFmpeg decoder compiled to wasm: the same sample-exact checks as on the desktop (its small WAV files go
    # to /tmp through NODERAWFS).
    if(SONICA_WITH_FFMPEG)
        add_executable(sonica_decoder_test decoder_test.cpp)
        target_link_libraries(sonica_decoder_test PRIVATE sonica::engine)
        target_link_options(sonica_decoder_test PRIVATE -sNODERAWFS=1 -sALLOW_MEMORY_GROWTH=1 -sEXIT_RUNTIME=1)
        add_test(NAME decoder COMMAND ${SONICA_NODE} $<TARGET_FILE:sonica_decoder_test> ${CMAKE_CURRENT_SOURCE_DIR}/data)
    endif()
elseif(CMAKE_CROSSCOMPILING)
    # Phones: built so CI proves it compiles; run on a device or emulator with the golden folder copied over.
else()
    add_test(NAME dsp_golden COMMAND sonica_dsp_golden_test ${CMAKE_CURRENT_SOURCE_DIR}/golden)
endif()

if(SONICA_WITH_FFMPEG AND NOT CMAKE_CROSSCOMPILING)
    add_executable(sonica_decoder_test decoder_test.cpp)
    target_link_libraries(sonica_decoder_test PRIVATE sonica::engine)
    add_test(NAME decoder COMMAND sonica_decoder_test ${CMAKE_CURRENT_SOURCE_DIR}/data)
endif()

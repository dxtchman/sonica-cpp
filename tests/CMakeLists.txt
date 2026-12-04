# The C++ sound code against the Kotlin original's results (tests/golden).
add_executable(sonica_dsp_golden_test dsp_golden_test.cpp)
target_link_libraries(sonica_dsp_golden_test PRIVATE sonica::dsp)
if(EMSCRIPTEN)
    # Under Node, reading the real golden files from disk.
    target_link_options(sonica_dsp_golden_test PRIVATE -sNODERAWFS=1 -sALLOW_MEMORY_GROWTH=1 -sEXIT_RUNTIME=1)
    add_test(NAME dsp_golden COMMAND node $<TARGET_FILE:sonica_dsp_golden_test> ${CMAKE_CURRENT_SOURCE_DIR}/golden)
elseif(CMAKE_CROSSCOMPILING)
    # Phones: built so CI proves it compiles; run on a device or emulator with the golden folder copied over.
else()
    add_test(NAME dsp_golden COMMAND sonica_dsp_golden_test ${CMAKE_CURRENT_SOURCE_DIR}/golden)
endif()

if(SONICA_WITH_FFMPEG AND NOT CMAKE_CROSSCOMPILING)
    add_executable(sonica_decoder_test decoder_test.cpp)
    target_link_libraries(sonica_decoder_test PRIVATE sonica::engine)
    add_test(NAME decoder COMMAND sonica_decoder_test)
endif()

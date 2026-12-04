# Sonica on the web: the same C++ engine compiled to WebAssembly (only built by Emscripten: emcmake cmake ...).
#
#   sonica-dsp.wasm             the sound chain alone (engine/src/c_api.cpp + the DSP). A standalone .wasm with no
#                               JavaScript glue: the AudioWorklet (sonica-worklet.js) instantiates it itself on the
#                               browser's audio thread. No threads, no SharedArrayBuffer.
#   sonica-engine.js/.wasm      the whole engine with FFmpeg decoding. For now it proves the engine and FFmpeg
#                               build, link and decode for the web; the web player's decode API comes later.
#
# Everything the browser needs lands in <build>/apps/web/dist/, laid out the way it will be served (next to the
# Sonica web app at /web/sonica/ inside Jellyfin), with the demo page in dist/demo/.

if(NOT EMSCRIPTEN)
    message(FATAL_ERROR "apps/web is the WebAssembly build: configure with emcmake cmake")
endif()

set(SONICA_WEB_DIST "${CMAKE_CURRENT_BINARY_DIR}/dist")
set(SONICA_WEB_DIST "${SONICA_WEB_DIST}" PARENT_SCOPE)
# The sound chain's C API: everything in sonica.h.
set(_sonica_c_api
    _sonica_version
    _sonica_settings_default _sonica_settings_preset
    _sonica_preset_count _sonica_preset_name _sonica_preset_group
    _sonica_guard_db
    _sonica_chain_new _sonica_chain_free _sonica_chain_configure _sonica_chain_process
    _sonica_chain_is_transparent _sonica_chain_flush _sonica_chain_set_fx _sonica_chain_altered _sonica_chain_prepare_fx)
# The settings struct's layout, so the JavaScript never hard-codes an offset (src/settings_layout.c).
set(_sonica_layout_api
    _sonica_web_settings_size _sonica_web_field_count _sonica_web_field_name
    _sonica_web_field_offset _sonica_web_field_kind _sonica_web_field_length)

# ---------------------------------------------------------------- sonica-dsp.wasm (the AudioWorklet's)

set(_dsp_exports ${_sonica_c_api} ${_sonica_layout_api} _malloc _free)
list(JOIN _dsp_exports "," _dsp_exports_csv)

add_executable(sonica_dsp_wasm src/settings_layout.c)
target_link_libraries(sonica_dsp_wasm PRIVATE sonica::dsp)
set_target_properties(sonica_dsp_wasm PROPERTIES
    OUTPUT_NAME sonica-dsp
    SUFFIX ".wasm"
    C_STANDARD 11
    C_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY "${SONICA_WEB_DIST}")
target_link_options(sonica_dsp_wasm PRIVATE
    # A plain .wasm (no JS glue) as a "reactor": no main(), _initialize() runs the C++ constructors.
    -sSTANDALONE_WASM=1
    --no-entry
    "-sEXPORTED_FUNCTIONS=${_dsp_exports_csv}"
    -sFILESYSTEM=0
    -sMALLOC=emmalloc
    # 4 MB holds a chain and its echo memory (1.5 MB, made when the worklet starts) without growing;
    # growing is still allowed, and the worklet re-reads memory.buffer when it does.
    -sINITIAL_MEMORY=4MB
    -sALLOW_MEMORY_GROWTH=1
    -sMAXIMUM_MEMORY=64MB
    -sSTACK_SIZE=64KB
    -sERROR_ON_UNDEFINED_SYMBOLS=1
    # Small: optimise the whole module for size at link time (wasm-opt keeps IEEE maths exactly as written).
    -Oz)

# ---------------------------------------------------------------- sonica-engine.js/.wasm (the full engine)

set(_engine_exports ${_sonica_c_api} _sonica_web_engine_info _sonica_web_probe _malloc _free)
list(JOIN _engine_exports "," _engine_exports_csv)

add_executable(sonica_engine_wasm src/engine_web.cpp)
target_link_libraries(sonica_engine_wasm PRIVATE sonica::engine)
set_target_properties(sonica_engine_wasm PROPERTIES
    OUTPUT_NAME sonica-engine
    SUFFIX ".js"
    RUNTIME_OUTPUT_DIRECTORY "${SONICA_WEB_DIST}")
target_link_options(sonica_engine_wasm PRIVATE
    # An ES module exporting createSonicaEngine(), for the page, a worker or Node. No threads.
    -sMODULARIZE=1
    -sEXPORT_ES6=1
    -sEXPORT_NAME=createSonicaEngine
    -sENVIRONMENT=web,worker,node
    "-sEXPORTED_FUNCTIONS=${_engine_exports_csv}"
    -sEXPORTED_RUNTIME_METHODS=FS,ccall,cwrap,UTF8ToString
    -sALLOW_MEMORY_GROWTH=1
    -sERROR_ON_UNDEFINED_SYMBOLS=1)

# ---------------------------------------------------------------- the JavaScript and the demo, next to the wasm

foreach(_file sonica-worklet.js sonica-dsp.js demo/index.html)
    configure_file("${CMAKE_CURRENT_SOURCE_DIR}/${_file}" "${SONICA_WEB_DIST}/${_file}" COPYONLY)
endforeach()

message(STATUS "Sonica web: ${SONICA_WEB_DIST}")

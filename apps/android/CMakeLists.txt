# libsonica.so: the Sonica engine for the Android app, reached from Kotlin through JNI
# (kotlin/com/andy/sonica/engine/SonicaNative.kt loads it with System.loadLibrary("sonica")).
#
# The top-level CMakeLists adds this folder when building for Android. The same file also builds the library for
# the computer's own JVM (Linux, macOS, Windows), so hosttest/ can check the JNI layer against the original Kotlin
# without a phone.
#
# Only the JNI entry points (Java_com_andy_sonica_engine_SonicaNative_*) are exported: everything else, the
# engine, FFmpeg and the C++ runtime included, stays inside the library, and whatever nothing calls is dropped.

add_library(sonica SHARED jni/sonica_jni.cpp)
target_link_libraries(sonica PRIVATE sonica::engine)
set_target_properties(sonica PROPERTIES
    OUTPUT_NAME sonica
    C_VISIBILITY_PRESET hidden
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
    LINK_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/jni/exports.map")
target_compile_options(sonica PRIVATE
    $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-Wall -Wextra -Wshadow -Wno-unused-parameter -ffunction-sections -fdata-sections>)

if(ANDROID)
    target_link_libraries(sonica PRIVATE log)
    target_link_options(sonica PRIVATE
        # Exports: the JNI functions only (the version script), and nothing from the static libraries linked in
        # (the engine, FFmpeg, libc++), which would otherwise clash with other libraries in the app.
        "LINKER:--version-script=${CMAKE_CURRENT_SOURCE_DIR}/jni/exports.map"
        "LINKER:--exclude-libs,ALL"
        # Drop the code nothing calls.
        "LINKER:--gc-sections"
        # 16 KB pages: required for apps on Android 15+ devices that use them (NDK r28 does this by default;
        # stated here so older NDKs and ANDROID_SUPPORT_FLEXIBLE_PAGE_SIZES=OFF can't undo it).
        "LINKER:-z,max-page-size=16384"
        # Fail at build time, not on the phone, if anything is missing.
        "LINKER:--no-undefined"
        "LINKER:-z,relro"
        "LINKER:-z,now"
        # Release: no symbol table (Gradle strips again when packaging; this keeps the prebuilt .so small too).
        "$<$<CONFIG:Release,MinSizeRel>:LINKER:--strip-all>")
else()
    # The computer's JVM, for hosttest/ (JAVA_HOME picks the JDK).
    find_package(JNI REQUIRED)
    target_include_directories(sonica PRIVATE ${JNI_INCLUDE_DIRS})
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        target_link_options(sonica PRIVATE
            "LINKER:--version-script=${CMAKE_CURRENT_SOURCE_DIR}/jni/exports.map"
            "LINKER:--exclude-libs,ALL"
            "LINKER:--gc-sections"
            "LINKER:--no-undefined")
    endif()
endif()

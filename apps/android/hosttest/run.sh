#!/usr/bin/env bash
# Builds libsonica for this computer's JVM and checks the JNI layer against the original Kotlin sound code:
# HostJniTest.kt runs the Android app's EqProcessor steps in Kotlin and the same buffers through
# SoundChainNative -> JNI -> C++, and every byte must match.
#
#   apps/android/hosttest/run.sh [audio folder for the decoder probe]
#
# Needs: CMake, Ninja, a C++20 compiler, FFmpeg development files (pkg-config) or -DSONICA_WITH_FFMPEG=OFF via
# SONICA_CMAKE_ARGS, a JDK 17 (JAVA_HOME, else the one Gradle keeps in ~/.gradle/jdks) and the Kotlin 2.0.21
# compiler (`kotlinc` on the PATH, else the jars Gradle already downloaded for the Sonica app).
# Build output goes to $SONICA_BUILD (default: build-android-host in the repository). JOBS sets parallel jobs (2).
set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
root="$(cd "$here/../../.." && pwd)"
build="${SONICA_BUILD:-$root/build-android-host}"
jobs="${JOBS:-2}"
audio="${1:-}"

if [ -z "${JAVA_HOME:-}" ]; then
    JAVA_HOME="$(ls -d "${GRADLE_USER_HOME:-$HOME/.gradle}"/jdks/*17* 2>/dev/null | grep -v '\.lock$\|\.tar\.gz$' | head -1 || true)"
fi
[ -n "${JAVA_HOME:-}" ] && [ -x "$JAVA_HOME/bin/java" ] || { echo "Set JAVA_HOME to a JDK 17"; exit 1; }
export JAVA_HOME
java="$JAVA_HOME/bin/java"

# 1. The library.
# shellcheck disable=SC2086
cmake -S "$here" -B "$build/native" -G Ninja -DCMAKE_BUILD_TYPE=Release ${SONICA_CMAKE_ARGS:-} >/dev/null
cmake --build "$build/native" -j "$jobs"
lib="$(dirname "$(find "$build/native/android" -maxdepth 1 -name 'libsonica.*' \( -name '*.so' -o -name '*.dylib' -o -name '*.dll' \) | head -1)")"

# 2. The Kotlin: the original sound code, SonicaNative + SoundChainNative, and the test.
kt="$root/tests/reference/kotlin/original"
sources=("$kt"/Dsp.kt "$kt"/AutoEqFormat.kt "$kt"/RoomTune.kt "$kt"/Resample.kt
         "$here"/../kotlin/com/andy/sonica/engine/*.kt "$here"/HostJniTest.kt)
classes="$build/classes"
rm -rf "$classes"
mkdir -p "$classes"
if command -v kotlinc >/dev/null 2>&1; then
    kotlinc -nowarn "${sources[@]}" -d "$classes"
    stdlib="$(dirname "$(readlink -f "$(command -v kotlinc)")")/../lib/kotlin-stdlib.jar"
else
    cache="${GRADLE_USER_HOME:-$HOME/.gradle}/caches/modules-2/files-2.1"
    jar() { find "$cache/$1/$2" -name "$2-$3.jar" | head -1; }
    v=2.0.21
    stdlib="$(jar org.jetbrains.kotlin kotlin-stdlib $v)"
    cp="$(jar org.jetbrains.kotlin kotlin-compiler-embeddable $v):$stdlib"
    cp="$cp:$(jar org.jetbrains.kotlin kotlin-script-runtime $v):$(jar org.jetbrains.kotlin kotlin-daemon-embeddable $v)"
    cp="$cp:$(jar org.jetbrains.kotlin kotlin-reflect 1.6.10):$(jar org.jetbrains.intellij.deps trove4j 1.0.20200330)"
    cp="$cp:$(jar org.jetbrains annotations 13.0):$(jar org.jetbrains.kotlinx kotlinx-coroutines-core-jvm 1.6.4)"
    "$java" -Xmx700m -cp "$cp" org.jetbrains.kotlin.cli.jvm.K2JVMCompiler -nowarn -no-reflect \
        -kotlin-home "$classes" -no-stdlib -classpath "$stdlib" "${sources[@]}" -d "$classes"
fi

# 3. Run it (-Xcheck:jni: the JVM checks every JNI call the library makes).
"$java" -Xmx300m -Xcheck:jni -Djava.library.path="$lib" -cp "$classes:$stdlib" \
    com.andy.sonica.engine.hosttest.HostJniTestKt ${audio:+"$audio"}

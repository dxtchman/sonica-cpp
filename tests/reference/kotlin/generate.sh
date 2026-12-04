#!/usr/bin/env bash
# Compiles the original Kotlin sound code plus GoldenGen.kt and writes tests/golden.
#
# Uses `kotlinc` when it is installed (CI installs it); otherwise the Kotlin compiler jars that Gradle already
# downloaded for the Sonica app (~/.gradle/caches), so nothing new is needed on a machine that builds the app.
# Kotlin 2.0.21, the version the Sonica app builds with.
set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
root="$(cd "$here/../../.." && pwd)"
golden="${1:-$root/tests/golden}"
work="${TMPDIR:-/tmp}/sonica-kotlin-golden"
rm -rf "$work"
mkdir -p "$work"
sources=("$here"/original/*.kt "$here"/gen/GoldenGen.kt)

# Kotlin 2.0's compiler can't read Java 22+'s module image: prefer the JDK 17 Gradle keeps for the app.
java="${JAVA:-}"
if [ -z "$java" ]; then
    java="$(ls -d "${GRADLE_USER_HOME:-$HOME/.gradle}"/jdks/*17*/bin/java 2>/dev/null | head -1 || true)"
    [ -n "$java" ] || java=java
fi

if command -v kotlinc >/dev/null 2>&1; then
    kotlinc -nowarn "${sources[@]}" -d "$work/classes" 2>&1 | grep -v '^warning' || true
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
        -kotlin-home "$work" -no-stdlib -classpath "$stdlib" "${sources[@]}" -d "$work/classes"
fi

"$java" -Xmx300m -cp "$work/classes:$stdlib" com.andy.sonica.golden.GoldenGenKt "$golden"

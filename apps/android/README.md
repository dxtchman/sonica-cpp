# Sonica C++ on Android: libsonica.so

The native library the Android app will load to run its sound through the C++ engine, so the phone sounds the
same as every other platform. Today the app shapes its sound in Kotlin (`EqProcessor` in
`app/src/main/java/com/andy/sonica/Equalizer.kt`, a Media3 `AudioProcessor` around the shared Kotlin `SoundChain`).
This library does the same job with the C++ engine. The JNI copies `EqProcessor.queueInput` step for step, and
`hosttest/` checks that every output byte matches the Kotlin.

## What is here

| File | What it is |
|---|---|
| `CMakeLists.txt` | `libsonica.so` from `jni/sonica_jni.cpp` + `sonica::engine` (the DSP, the FFmpeg decoder, miniaudio). The top-level CMakeLists adds it when building for Android. |
| `jni/sonica_jni.cpp` | The JNI functions (`Java_com_andy_sonica_engine_SonicaNative_*`). |
| `jni/exports.map` | Linker version script: only those JNI functions are exported. |
| `kotlin/com/andy/sonica/engine/SonicaNative.kt` | The matching `external fun` declarations, the settings layout and error codes. Loads the library. |
| `kotlin/com/andy/sonica/engine/SoundChainNative.kt` | `SoundChainNative`, which has the same calls as the Kotlin `SoundChain` plus the ByteBuffer calls a Media3 processor needs, and `NativeSoundSettings`, which has the same fields as `SoundSettings`. |
| `gradle/CMakeLists.txt` | What the app's Gradle build points at. It picks each ABI's FFmpeg and builds the repository with the tests and tools turned off. |
| `hosttest/` | Builds the library for the computer's JVM and checks it against the original Kotlin (`run.sh`). |

## The API

Everything is static on `object SonicaNative` (package `com.andy.sonica.engine`):

| Kotlin | Does |
|---|---|
| `version()`, `buildInfo()` | `"0.1.0"`, `"sonica 0.1.0; ffmpeg 8.1.3; output miniaudio"` |
| `settingsLayout()` | The library's settings layout. It is checked against the Kotlin constants when the library loads. |
| `presetCount()`, `presetName(i)`, `presetGroup(i)`, `presetValues(i, bandCount, out)` | The built-in EQ presets, stretched to 10, 15 or 31 bands |
| `guardDb(settings, sampleRate)` | How far "Prevent clipping" turns the sound down (the headphone correction included) |
| `responseDb(settings, hz, out, sampleRate, eq, correction)` | The EQ curve, for drawing it |
| `chainNew()`, `chainFree(h)` | One sound chain per player (the main player and the crossfade tail) |
| `chainConfigure(h, settings, sampleRate)` | All of `SoundSettings`, packed into one `FloatArray` (`S_SIZE` = 176 floats; `NativeSoundSettings.packInto` fills it) |
| `chainFlush(h)` | After a seek |
| `chainSetFx(h, lowCut, highpassHz, echoSend, echoMs, dry)` | Automix transition effects, from any thread |
| `chainIsTransparent(h, channels)`, `chainAltered(h)` | As `SoundChain.isTransparent` and `.altered` |
| `chainProcessPcm16(h, in, inPos, out, outPos, channels, frames, viz)` | **The phone's sound path**: 16-bit samples in direct ByteBuffers. Works exactly like `EqProcessor.queueInput`, dither and visualizer feed included. |
| `chainProcessFloat(...)`, `chainProcessFloatArray(...)` | Float samples in direct ByteBuffers or FloatArrays (for float PCM, and for the DJ Deck) |
| `probe(url)` / `probeInfo(url)` | What the engine's FFmpeg decoder makes of a file: `"FLAC 24-bit 96 kHz"`, rate, channels, duration |

How it is built:

- **No copies and no allocation while sound plays.** ByteBuffers are read and written in place
  (`GetDirectBufferAddress`) and FloatArrays through `GetPrimitiveArrayCritical`. The scratch floats for 16-bit
  samples live in the chain handle and grow only when a bigger buffer than any before arrives, as the Kotlin
  processor's own arrays do. Configuring copies the 176-float settings array once and reuses the chain's storage.
- **Nothing throws on the sound path.** Bad arguments come back as `ERR_*` codes. `SoundChainNative` turns them into
  exceptions with a readable message.
- **Threads.** Configure, process, flush and isTransparent must run on the sound thread (ExoPlayer's playback
  thread, where `EqProcessor` already calls them). `chainSetFx` may come from any thread: Automix sets effects from
  the main thread. The values go through a sequence lock and the sound thread takes them at its next buffer without
  ever waiting.
- **Loading is safe.** `SonicaNative.isAvailable` is false (and `loadError` says why) if the library can't be loaded
  or doesn't match the Kotlin file, so the app can fall back to the Kotlin chain.
- **Same sound as Kotlin, the oddities included.** With the visualizer on and nothing to change, `EqProcessor` still
  sends samples through float and back without dither, which scales them by 32767/32768. The JNI does the same, so
  the phone's output does not change when the app switches to it.

### Why the chain uses the engine's C++ classes, not `sonica.h`

The JNI is C++, so it can use the engine directly. It uses the C API wherever the C API has what it needs
(version, presets). For the chain itself, the C API is still missing three things this processor needs to match
the Kotlin:

1. whether the last buffer was changed (`SoundChain.altered`), which decides whether to dither;
2. the AutoEQ headphone correction (`SoundSettings.correction`);
3. a guard figure that includes that correction.

Once `sonica.h` has `sonica_chain_altered()` and correction fields in `sonica_sound_settings`, the JNI can switch to
the C API with a small edit, and Swift and JavaScript get AutoEQ the same way.

## How the app will use it

### 1. Build it with the app (Gradle `externalNativeBuild`)

In `app/build.gradle.kts`, with this repository checked out next to the app (or as a git submodule), and FFmpeg
built once per ABI with `cmake/ffmpeg/build-ffmpeg.sh android-arm64 <dir>/ffmpeg-android-arm64`:

```kotlin
android {
    ndkVersion = "28.2.13676358"
    defaultConfig {
        ndk { abiFilters += "arm64-v8a" }          // as today; add "x86_64" for the emulator
        externalNativeBuild {
            cmake {
                arguments += listOf("-DSONICA_FFMPEG_DIR=/path/to/ffmpeg-builds", "-DANDROID_STL=c++_static")
                targets += "sonica"
            }
        }
    }
    externalNativeBuild {
        cmake {
            path = file("../../sonica-cpp/apps/android/gradle/CMakeLists.txt")
            version = "3.22.1"
        }
    }
    // The Kotlin side of the library.
    sourceSets.getByName("main").java.srcDir("../../sonica-cpp/apps/android/kotlin")
}
```

### 2. Or drop in a prebuilt library

Build it as described in "Building by hand" below and copy `libsonica.so` to `app/src/main/jniLibs/arm64-v8a/`.
Add `apps/android/kotlin` as a source folder, or copy the two Kotlin files.

Either way: the app's `-keep class com.andy.sonica.** { *; }` and `-dontobfuscate` already keep the
`external fun` names that the JNI symbols are bound to. `useLegacyPackaging = false` stores the library
uncompressed in the APK. AGP 8.5.1+ (the app uses 8.7.3) aligns it to 16 KB there, and the library's own segments
are 16 KB aligned, so it loads on Android 15+ devices that use 16 KB pages.

### 3. The change in `EqProcessor`

```kotlin
private val chain = SoundChainNative()              // was SoundChain()

// once, in the app:
fun SoundSettings.toNative() = NativeSoundSettings(eqOn, bands, freqs, qs, bass, treble, preamp,
    correction?.let { c -> NativeCorrection(c.preamp, c.filters.map { NativeFilter(it.type, it.fc, it.gain, it.q) }) },
    autoHeadroom, replayGainDb, mono, balance, width, crossfeed, vocals, bitPerfect)

private fun recompute() {
    ...
    chain.configure(Eq.soundSettings().toNative(), sr)   // was chain.configure(Eq.soundSettings(), sr)
}

override fun queueInput(inputBuffer: ByteBuffer) {
    if (seen != Eq.version) recompute()
    val bytes = inputBuffer.remaining()
    if (bytes == 0) return
    val inCh = inputAudioFormat.channelCount.coerceIn(1, 8)
    val frames = bytes / (inCh * 2)
    val viz = feedsVisualizer && Viz.enabled
    if (viz && vizBuf.size < frames) vizBuf = FloatArray(frames)
    val out = replaceOutputBuffer(frames * (if (inCh == 4) 2 else inCh) * 2)
    chain.processPcm16(inputBuffer, out, inCh, if (viz) vizBuf else null)   // passthrough, process and dither in one call
    if (viz) {
        for (f in 0 until frames) { vizSkip = !vizSkip; if (vizSkip) Viz.push(vizBuf[f]) }
        Viz.mark()
    }
    out.flip()
}
```

The fx properties (`fxLowCut`, `fxHighpassHz`, `fxEchoSend`, `fxEchoMs`, `fxDry`, `resetFx()`) work as they do on
the Kotlin chain, so `PlaybackService`'s Automix code stays as it is.

## Building by hand

The machine needs the NDK (r28: 16 KB pages by default) and the FFmpeg for that ABI
(`cmake/ffmpeg/build-ffmpeg.sh android-arm64 <dir>`, with `ANDROID_NDK_HOME` set).

```sh
NDK=$HOME/Android/Sdk/ndk/28.2.13676358
cmake -S . -B build-android-arm64 -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE=$NDK/build/cmake/android.toolchain.cmake \
    -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=24 \
    -DFFMPEG_ROOT=$HOME/.cache/sonica-cpp/ffmpeg-android-arm64 \
    -DCMAKE_BUILD_TYPE=Release
cmake --build build-android-arm64 --target sonica -j2
# -> build-android-arm64/apps/android/libsonica.so (stripped in Release)
```

To check it:

```sh
BIN=$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin
$BIN/llvm-nm -D --defined-only build-android-arm64/apps/android/libsonica.so   # only Java_com_andy_sonica_engine_SonicaNative_*
$BIN/llvm-readelf -lW build-android-arm64/apps/android/libsonica.so | grep LOAD  # alignment 0x4000 on every LOAD
```

The JNI layer against the original Kotlin, on the computer (JDK 17 and the Kotlin 2.0.21 compiler; `run.sh` finds
the ones Gradle keeps for the app):

```sh
apps/android/hosttest/run.sh [folder of songs to probe]
```

## ABIs and sizes

| ABI | Status | Stripped size |
|---|---|---|
| arm64-v8a | The app's only ABI. Built and checked: exports, 16 KB alignment. | 2.99 MB with FFmpeg (268 KB without) |
| x86_64 | For the emulator. Built and checked with FFmpeg (`build-ffmpeg.sh android-x86_64`). | 3.15 MB with FFmpeg (268 KB without) |
| armeabi-v7a | Should build (FFmpeg has `android-armv7`). Not tried, and the app doesn't ship it. | |

Almost all of the 2.99 MB is FFmpeg's decoders and demuxers, pulled in by `probe()`. The miniaudio output is
linked in only when a JNI function calls it. None does yet, so it isn't in the library: a test link with it added
grew the library by about 115 KB.

## Not done yet

- **Not in the app.** Nothing in the Sonica app loads this yet; the steps above describe the switch.
- **Not run on a phone.** It was built for arm64-v8a and x86_64. The JNI layer was run and checked only on the
  computer's JVM (x86_64 Linux, `-Xcheck:jni`), where `hosttest/run.sh` passes all 58 checks. The DSP's bit-identity on ARM is a property of the engine
  (`-ffp-contract=off`). Running `tests/sonica_dsp_golden_test` on a device would prove it, and that hasn't been done.
- **The player.** Only the sound chain and a decoder probe are reachable from Kotlin. Decoding songs and playing
  them through miniaudio (AAudio) on the C++ side come with the engine's player stage. The JNI will grow with
  the C API then.
- **No network in FFmpeg.** The Android FFmpeg build reads files and pipes only, so `probe()` takes a path or
  `pipe:<fd>` (from a `ParcelFileDescriptor`). Streaming stays with ExoPlayer for now.
- **C API parity.** See "Why the chain uses the engine's C++ classes" above.

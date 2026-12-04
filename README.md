# Sonica C++

Sonica is a music player for your own music server (Jellyfin, Emby, Plex or Subsonic). **Sonica C++ is Sonica
rebuilt from scratch in C++**, so that one small, fast engine plays the music on every device: Android phones,
iPhones, Windows, Mac and Linux computers, and the web version that lives inside Jellyfin.

The current app, [dxtchman/sonica](https://github.com/dxtchman/sonica), stays exactly as it is. It is the
reference: Sonica C++ must look, act and sound like it. Nothing here replaces it until the new version is at
least as good on a real device.

## What it's for

- **Fast and light.** As little CPU, memory and battery as possible. The current desktop app runs on Java and
  uses around 575 MB of memory; the new engine plays music in about 10 MB with its own small FFmpeg (about 46 MB
  with a Linux distribution's full FFmpeg).
- **The same app everywhere.** Phones look and act exactly like the current Android app. Computers look and act
  exactly like the current Linux desktop app. The web version inside Jellyfin (at `/web/sonica/`) is part of it.
- **The same sound everywhere.** The equalizer, volume leveling, Automix and the rest must give the same result,
  to the last bit, on every platform. This is checked automatically against the original app's own code (see
  [Identical sound](#identical-sound)).

## Where it stands

Nothing is called done until it has been tried on the real devices it's for (a Samsung phone and a Linux PC
today). "Builds in CI" only means a GitHub machine compiled it, which proves the code is right for that system,
not that the app works there.

| Part | Status |
|---|---|
| Sound chain: EQ (10, 15 and 31 bands, presets), preamp, Prevent clipping, limiter, mono, balance, width, crossfeed, karaoke stems, Automix transition effects, headphone correction (AutoEQ) | **Done and tested on Linux**: bit-identical to the Kotlin original |
| Resampler (sample-rate conversion) and dither | **Done and tested on Linux**: bit-identical |
| Decoding songs (FFmpeg) | **First version done, tested on Linux**: sample-exact seeking (MP3s too), damaged frames skipped, same quality tag and track choice as the Kotlin app |
| Sound output (miniaudio) | **First version done, tested on Linux** (PulseAudio/PipeWire; played to the silent test device here, not yet listened to) |
| `sonica-play`, a command-line player for trying the engine | **Works on Linux** |
| Windows, macOS | **Builds and passes every test in CI**: the sound is bit-identical to the Kotlin on all 28 sound cases on Windows (Visual Studio) and on Apple Silicon Macs, and `sonica-play` renders and plays a test song to the silent device (9 MB on Windows, 6.5 MB on the Mac). **Never tried on a real Windows PC or Mac** |
| iPhone | **Builds in CI** (the engine, FFmpeg and sound output compile and link for the iPhone). No app yet; can only be built on GitHub's Macs from here |
| Android | `libsonica.so` for the app **builds** for arm64-v8a and x86_64 (checked here with the Android NDK). Its JNI, run on a computer's Java, gives byte-identical results to the Kotlin app's own sound steps (58 checks). **Not yet on the phone** |
| Web | `sonica-dsp.wasm` (42 KB) runs the sound chain in an AudioWorklet: **bit-identical to the Kotlin** under Node and in Chromium. The whole engine with FFmpeg builds for WebAssembly (2.1 MB, 1.0 MB compressed). **Not yet inside Jellyfin**; no screens yet |
| The player (gapless, two lanes), Automix, DJ Deck, beat analysis, library sync, database, settings, all screens | **Not started** |

## How it fits together

One engine, written once in C++20, does all the work. Each platform adds only a thin layer of "glue": its screens
and the system features that only it has (lock screen, media buttons, CarPlay and so on).

```
  Android app     iPhone app      Desktop app             Web (inside Jellyfin)
  Kotlin/Compose  SwiftUI         Windows / Mac / Linux   WebAssembly
  screens         screens         native screens per OS   HTML screens
       |               |                |                       |
       +--------- sonica.h: the engine's C interface -----------+
                               |
            +------------------------------------------+
            |            the Sonica engine (C++20)     |
            |  decoding      FFmpeg                    |
            |  sound chain   EQ, guard, limiter, ...   |
            |  player        gapless, two lanes        |
            |  Automix, DJ Deck, beat analysis         |
            |  library sync, database, settings        |
            +------------------------------------------+
                               |
     sound output: miniaudio on Windows (WASAPI), Mac and iPhone (Core Audio),
     Linux (PulseAudio, PipeWire, ALSA), Android (AAudio, OpenSL ES);
     an AudioWorklet on the web
```

**The engine** (`engine/`):

- **Decoding**: FFmpeg, in a small audio-only build of our own (`cmake/ffmpeg/build-ffmpeg.sh`) with just the
  formats a music library has, the same FFmpeg version on every platform.
- **Sound output**: [miniaudio](https://miniaud.io), one small C library that talks to each system's own audio:
  WASAPI on Windows, Core Audio on the Mac and iPhone, PulseAudio/PipeWire/ALSA on Linux, AAudio or OpenSL ES on
  Android. On the web, an AudioWorklet plays what the engine makes.
- **Sound processing**, translated line by line from the Kotlin of the current app:
  `Dsp.kt` (EQ, preamp, Prevent clipping, limiter, the stereo stage), `Resample.kt`, `AutomixCore.kt`,
  `RoomTune.kt` and `Spectrum.kt` from `shared/common`; the DJ Deck from `shared/dj` (`DjEngine.kt`, `DjDsp.kt`);
  beat analysis from `AnalysisCore.kt`.
- **Library sync** with Jellyfin, Emby, Plex and Subsonic, a SQLite database, and settings (later stages).
- **`sonica.h`**, a plain C interface. Everything outside the engine calls these functions: Kotlin on Android
  through JNI, Swift on the iPhone, JavaScript on the web. Today it covers the sound chain; it grows stage by
  stage.

**The glue for each platform** (`apps/`):

- **Android** (`apps/android`): the current app's Kotlin Compose screens are kept (or ported), and they drive the
  engine through JNI (`libsonica.so`) instead of the Kotlin audio code.
- **iPhone** (`apps/ios`): SwiftUI screens that match the Android ones, calling the engine; background audio, the
  lock screen and Control Center, CarPlay and AirPlay.
- **Desktop: Windows, Mac, Linux** (`apps/desktop`): screens that match the current Linux desktop app, **built
  natively for each system** (decided: the lightest result, chosen over one shared toolkit such as Qt Quick).
  The Mac gets SwiftUI/AppKit and Windows its own native UI; for Linux the choice between GTK 4 and Qt Widgets is
  still to be made when that stage starts (the reference PC runs KDE Plasma, whose own toolkit is Qt).
- **Web** (`apps/web`): the engine compiled to WebAssembly, playing through an AudioWorklet, served by Jellyfin at
  `/web/sonica/` like the current web version. With no shared desktop toolkit, the web gets its own HTML screens
  over the same engine, matching the desktop look.

## Identical sound

The same song with the same settings must come out the same on every device. How that's guaranteed:

- The sound code is **translated line by line** from the Kotlin: the same operations in the same order, with the
  same precision (`Float` stays `float`, `Double` stays `double`).
- **No compiler shortcuts.** C++ compilers may fuse a multiply and an add into one instruction or reorder maths
  to make it faster, and each processor rounds that a little differently. The engine is compiled with those
  shortcuts turned off (`-ffp-contract=off`, no fast-math; `/fp:precise` on Windows).
- **Kotlin's number rules** (how a number is rounded or cut to a whole number, what happens when it's out of
  range) are copied exactly by small helpers in `engine/include/sonica/kt.hpp`.
- **Checked against the original.** The original Kotlin code (copied unchanged into `tests/reference/kotlin`)
  produces "golden" files from test signals; the C++ test runs the same signals through the C++ and compares
  every sample. CI also re-creates the golden files from the Kotlin on every run and checks the C++ against
  those too, so any drift shows up.

**Results so far: 100% bit-identical** on all 24 sound-chain cases (EQ presets on 10, 15 and 31 bands,
headphone correction, karaoke stems, Automix effects, the limiter, mono, balance, width, crossfeed, other sample
rates, a seek in the middle), the 4 resampler cases and dither, on Linux (GCC), Windows (Visual Studio), Apple
Silicon Macs (an ARM processor with a different maths library) and in WebAssembly (Node and Chromium); plus 287
facts about the EQ maths (filter coefficients, response curves, presets, labels).

One honest limit: functions like sine and power come from each system's maths library, and those can differ from
Java's in the 16th digit. On the test sounds that never changes a sample, but two of the 287 EQ facts (a curve
height used for drawing) differ from the Kotlin in the 16th digit, which is why those facts are compared to
within a billionth. The iPhone and Android builds compile the same test; it runs there once it's on a device.

The full rules for translating more code: [docs/IDENTICAL_SOUND.md](docs/IDENTICAL_SOUND.md).

## First measurements

On Linux, a Ryzen 5 5600X, with `sonica-play`:

| Test | Result |
|---|---|
| 3:20 song, 96 kHz 24-bit FLAC, Rock EQ + width, resampled to 48 kHz, written to a file | 4.5 s (44 times faster than playing it) |
| 320 kbps MP3 with the 31-band EQ, written to a file | 207 times faster than playing it |
| Playing a song with the EQ on | about 0.3% of one CPU core (it wakes up about once a second) |
| Memory while playing | about 9 MB of the program's own memory. With Sonica's small FFmpeg that's about all of it; with Fedora's full FFmpeg the usual count (RSS) shows about 46 MB, the rest being that FFmpeg's 230 shared libraries mapped from disk. The current (Java) desktop app uses about 575 MB |

These were played to miniaudio's silent test device, not listened to.

## Known gaps

Found by the reviews and not fixed yet, on purpose, because they belong to later stages:

- **Bit-perfect output on Windows exclusive mode** (and other devices that only take whole-number samples):
  miniaudio converts the engine's floats itself, which changes untouched 16-bit samples by one step. The fix is
  Sonica's own exclusive-mode output that picks the song's rate and format, as the Kotlin app's `Wasapi.kt` does
  (player stage).
- **Streaming**: Sonica's own small FFmpeg reads files only. The engine will fetch songs itself and hand them to
  FFmpeg (player stage); until then `sonica-play` plays local files (a distribution's FFmpeg also plays addresses).
- **Opening songs with a huge embedded cover** (a 3000×3000 PNG) costs FFmpeg about 50 ms and a brief 25 MB, as
  it does in the Kotlin app.
- **Headphone correction (AutoEQ) through `sonica.h`**: the C++ engine and the Android JNI have it; the C
  interface used by the web and iPhone doesn't yet.
- **Speed**: the resampler is the costliest step (about 1% of a core for 44.1→48 kHz). The reviews measured a
  1.3× speed-up that keeps the output bit-identical; not adopted yet.
- **The Kotlin app's own 16-bit output** (`Dither.to16`) scales by 32767, so loud untouched 16-bit samples come
  back one step off. The C++ copies it exactly for now, to stay identical; worth fixing in both together.

## The plan

1. **The engine**: the sound chain *(done)*; decoding and sound output *(first version done)*; the player with
   gapless playback and two lanes (for crossfades and Automix); Automix; the DJ Deck; beat analysis; library sync;
   the database and settings.
2. **Linux desktop** screens, until they match the current Linux app.
3. **Windows and Mac**, with the same screens.
4. **Android**: the current app running on the engine.
5. **iPhone**.
6. **Web**, inside Jellyfin.

Each step is tested on the user's own devices before the next one is called done.

---

## Building

You need CMake 3.21 or newer, Ninja and a C++20 compiler (a recent GCC or Clang, Visual Studio 2022, or Xcode).
Every build has the same switches:

| CMake option | Default | What it does |
|---|---|---|
| `SONICA_WITH_FFMPEG` | ON | decode with FFmpeg (`-DFFMPEG_ROOT=<dir>` for a prebuilt FFmpeg, otherwise pkg-config) |
| `SONICA_WITH_OUTPUT` | ON (OFF on the web) | play through miniaudio |
| `SONICA_BUILD_TESTS` | ON | the golden test and the decoder test |
| `SONICA_BUILD_TOOLS` | ON on computers, OFF on phones and the web | `sonica-play` |

On a machine short of memory, build with two jobs: `cmake --build build -j2`, and `JOBS=2` for
`build-ffmpeg.sh` (its default is already 2).

### Linux

With the distribution's FFmpeg:

```sh
# Fedora: sudo dnf install cmake ninja-build gcc-c++ ffmpeg-free-devel   (or RPM Fusion's ffmpeg-devel)
# Ubuntu/Debian: sudo apt install cmake ninja-build g++ pkg-config libavformat-dev libavcodec-dev libswresample-dev libavutil-dev
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build
build/tools/sonica-play/sonica-play song.flac --eq --preset Rock
build/tools/sonica-play/sonica-play song.flac --eq --preset Rock --wav out.wav   # no speakers needed
```

With Sonica's own small FFmpeg, linked in (what a release would ship; needs `nasm` on x86-64):

```sh
cmake/ffmpeg/build-ffmpeg.sh linux "$HOME/.cache/sonica-cpp/ffmpeg-linux"
cmake -S . -B build-static -G Ninja -DCMAKE_BUILD_TYPE=Release -DFFMPEG_ROOT="$HOME/.cache/sonica-cpp/ffmpeg-linux"
cmake --build build-static && ctest --test-dir build-static
```

### Windows

In a "x64 Native Tools Command Prompt for VS 2022", with [vcpkg](https://vcpkg.io):

```bat
vcpkg install "ffmpeg[core,avcodec,avformat,swresample]:x64-windows"
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DFFMPEG_ROOT=C:/vcpkg/installed/x64-windows
cmake --build build
set PATH=C:\vcpkg\installed\x64-windows\bin;%PATH%
ctest --test-dir build
```

### macOS

```sh
cmake/ffmpeg/build-ffmpeg.sh macos "$HOME/sonica-ffmpeg/macos"
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_DEPLOYMENT_TARGET=11.0 \
  -DFFMPEG_ROOT="$HOME/sonica-ffmpeg/macos"
cmake --build build && ctest --test-dir build
```

(Homebrew's FFmpeg also works: `brew install ffmpeg pkg-config`, then configure without `FFMPEG_ROOT`.)

### iPhone

On a Mac with Xcode. This builds the engine (and, as a link check, the tests and `sonica-play`); the app itself
will live in `apps/ios`.

```sh
cmake/ffmpeg/build-ffmpeg.sh ios "$HOME/sonica-ffmpeg/ios"
cmake -S . -B build-ios -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_ARCHITECTURES=arm64 -DCMAKE_OSX_DEPLOYMENT_TARGET=15.0 \
  -DCMAKE_MACOSX_BUNDLE=OFF -DFFMPEG_ROOT="$HOME/sonica-ffmpeg/ios"
cmake --build build-ios
```

### Android

With the Android NDK r28 (`ANDROID_NDK_HOME` pointing at it, for example `~/Android/Sdk/ndk/28.2.13676358`):

```sh
cmake/ffmpeg/build-ffmpeg.sh android-arm64 "$HOME/sonica-ffmpeg/android-arm64"
cmake -S . -B build-android -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_TOOLCHAIN_FILE="$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake" \
  -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=24 -DFFMPEG_ROOT="$HOME/sonica-ffmpeg/android-arm64"
cmake --build build-android        # makes build-android/apps/android/libsonica.so
```

How the app's Gradle build uses it, and a check of the JNI layer on the computer: `apps/android/README.md`.

### Web

With [Emscripten](https://emscripten.org) (the version is in `apps/web/EMSDK_VERSION`) activated in the shell:

```sh
cmake/ffmpeg/build-ffmpeg.sh wasm "$HOME/sonica-ffmpeg/wasm"
emcmake cmake -S . -B build-web -G Ninja -DCMAKE_BUILD_TYPE=Release -DFFMPEG_ROOT="$HOME/sonica-ffmpeg/wasm"
cmake --build build-web
ctest --test-dir build-web          # the tests run under Node
```

Everything the browser needs ends up in `build-web/apps/web/dist/`, laid out as it will be served.

### Re-creating the golden files from the Kotlin original

Needs Java 17 and either the Kotlin 2.0.21 compiler (`kotlinc`) on the PATH, or the Sonica app's Gradle caches
(`~/.gradle`), which already hold it:

```sh
tests/reference/kotlin/generate.sh            # writes tests/golden
build/tests/sonica_dsp_golden_test tests/golden
```

## CI

`.github/workflows/ci.yml` runs on every push, every pull request and by hand. It builds and tests on Linux,
re-creates the golden files from the original Kotlin and checks the C++ against them (and reports whether the
committed files still match), builds and tests on Windows (MSVC, FFmpeg from vcpkg) and macOS (Apple Silicon),
builds for the iPhone, builds `libsonica.so` for Android and the WebAssembly engine for the web (both kept as
downloads, the web's tests run in Node). On Linux, Windows and macOS it also renders a test song through
`sonica-play` and plays it to miniaudio's silent device. Nothing in CI publishes or deploys anything.

## Repository layout

```
engine/                    the engine
  include/sonica/          its C++ headers, kt.hpp (Kotlin's number rules) and sonica.h (the C interface)
  src/dsp/                 the sound chain, EQ maths, resampler (translated from the Kotlin)
  src/decode/              FFmpeg decoding
  src/output/              sound output through miniaudio
  third_party/miniaudio/   miniaudio 0.11.26, unchanged
tools/sonica-play/         command-line player
tests/                     dsp_golden_test.cpp (C++ against the Kotlin), chain_robustness_test.cpp, decoder_test.cpp
  data/                    small test songs for the decoder (an MP3, a damaged FLAC, two tracks, a rate change)
  golden/                  the golden files, written by the original Kotlin
  reference/kotlin/        the original Kotlin sound code (unchanged copies), GoldenGen.kt, generate.sh
cmake/                     SonicaFFmpeg.cmake (finds FFmpeg); ffmpeg/build-ffmpeg.sh (the small FFmpeg)
apps/android/              the Android glue: JNI, libsonica.so
apps/ios/                  the iPhone app (to come)
apps/desktop/              the desktop apps (to come; native screens per system)
apps/web/                  the web build: WebAssembly engine and AudioWorklet
docs/                      IDENTICAL_SOUND.md: the rules for translating sound code
.github/workflows/ci.yml   CI
```

## Rules of the project

- The current app (dxtchman/sonica) is the reference and is never changed from here.
- Nothing is done until the user has tried it on their own devices (a Samsung phone and a Linux PC).
- Sound code is translated line by line, and the golden test must stay 100% green.

## Licenses

- **miniaudio**: public domain or MIT-0, your choice (`engine/third_party/miniaudio/LICENSE`).
- **FFmpeg**: LGPL 2.1 or later. Sonica's small build has no GPL parts. Shipping it linked into the app means
  following the LGPL's terms (for example, letting people relink it, or linking it as a separate library); to be
  settled before any public release.
- **This repository** is public but has no license file yet, so for now all rights are reserved.

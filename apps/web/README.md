# Sonica on the web

The web version of Sonica C++ runs the **same C++ engine** as the PC, Android and iPhone apps, compiled to
WebAssembly with Emscripten. Its sound comes out of an **AudioWorklet** that runs the engine's own sound chain
(EQ, clipping guard, volume levelling, mono, balance, width, crossfeed, karaoke stems, Automix effects, limiter),
so the web sounds bit-identical to the other platforms. Today's Sonica Web (Kotlin compiled to wasm) uses the
browser's own Web Audio filters instead (`core/src/wasmJsMain/resources/sonica-audio.js` in the Kotlin app), which
sound close but not identical.

## What's here

| File | What it is |
| --- | --- |
| `CMakeLists.txt` | The web targets. Only used by an Emscripten build (`emcmake cmake`). |
| `src/settings_layout.c` | Tells the JavaScript where every field of `sonica_sound_settings` sits in memory (offsets come from the compiler; a static check stops the build if `sonica.h` gains a field that isn't listed). |
| `src/engine_web.cpp` | Two small functions for the full-engine module: `sonica_web_engine_info()` and a decoder smoke test, `sonica_web_probe(path)`. |
| `sonica-worklet.js` | The `AudioWorkletProcessor` (`registerProcessor('sonica-chain', ...)`). It instantiates `sonica-dsp.wasm` itself, keeps one `sonica_chain`, turns Web Audio's planar blocks into interleaved frames, runs `sonica_chain_process` and writes the result back. Nothing is allocated per block. |
| `sonica-dsp.js` | Main-thread helper: `createSonicaNode(audioContext, { wasmUrl, workletUrl })` gives `{ node, presets, state, setSettings(), setPreset(), setFx(), flush(), dispose() }`. |
| `demo/index.html` | Try it: pick a local song, then switch the EQ, pick a preset and move the width slider. |
| `test/worklet_golden_test.mjs` | Node test (run by ctest): the real worklet file and the real `sonica-dsp.wasm`, fed 128-frame planar blocks, against the Kotlin golden outputs. |
| `test/engine_smoke_test.mjs` | Node test (run by ctest): the full engine module starts and decodes a WAV. |
| `test/browser_golden.html` | The same golden comparison in a real browser (OfflineAudioContext, silent). |
| `EMSDK_VERSION` | The Emscripten version this was built and tested with. |

## What the build makes

Everything the browser needs lands in `<build>/apps/web/dist/`, laid out the way it will be served:

| File | Size | gzip -9 | |
| --- | ---: | ---: | --- |
| `sonica-dsp.wasm` | 41,713 B | 21,875 B | The sound chain alone: a standalone wasm with no Emscripten JavaScript. Its only import is `env.emscripten_notify_memory_growth`. 4 MB of memory, growable. |
| `sonica-worklet.js` | ~15 KB | | The AudioWorklet. |
| `sonica-dsp.js` | ~6 KB | | The page-side helper. |
| `sonica-engine.wasm` | 2,103,911 B | 1,037,543 B | The full engine with FFmpeg 8.1.3 (audio-only build). Not yet optimised for size. |
| `sonica-engine.js` | 67,594 B | | Emscripten's ES module loader, `createSonicaEngine()`. |
| `demo/index.html` | | | The demo page. |

Without FFmpeg (`-DSONICA_WITH_FFMPEG=OFF`), `sonica-engine.wasm` is 49,338 B.

### How the worklet gets its wasm

An `AudioWorkletGlobalScope` has no `fetch()`, no `importScripts()` and no `TextDecoder`. So the page fetches
`sonica-dsp.wasm` and hands the bytes to the node in `processorOptions.wasmBytes` (or an already compiled
`WebAssembly.Module` in `processorOptions.wasmModule`), and the worklet compiles and instantiates it on the audio
thread. There are no threads and no `SharedArrayBuffer`, so the page doesn't need to be cross-origin isolated
(the Jellyfin page isn't).

### Settings

Settings travel as port messages and are written straight into the C struct `sonica_sound_settings` in wasm
memory, by the field's C name in camelCase (`eq_on` -> `eqOn`, `replay_gain_db` -> `replayGainDb`). The
JavaScript hard-codes no offsets: at start-up it reads every field's name, offset, type and length from the wasm
(`src/settings_layout.c`, filled in by `offsetof`/`sizeof`/`_Generic`), so JavaScript and C can't drift apart.
Unknown names are refused with an error.

```js
import { createSonicaNode } from './sonica-dsp.js';
const ctx = new AudioContext();
const sonica = await createSonicaNode(ctx);
ctx.createMediaElementSource(audio).connect(sonica.node).connect(ctx.destination);
await sonica.setPreset('Rock', 10);          // or 15 / 31 bands; leaves the EQ switch alone
await sonica.setSettings({ eqOn: true, width: 1.4, crossfeed: true });
sonica.presets;                              // [{ index, name, group }] from the engine
sonica.state;                                // what the audio thread is using, plus guardDb
```

By default the node is stereo (`channelCountMode: 'explicit'`): Web Audio folds mono and surround to stereo before
the chain, as the Sonica decoder does on the other platforms.

## Building

On Linux or macOS, with CMake 3.21+, Ninja, git, curl and Python 3. Keep builds on disk, not in a RAM `/tmp`.

```sh
# 1. Emscripten (the version in apps/web/EMSDK_VERSION)
git clone https://github.com/emscripten-core/emsdk ~/.cache/sonica-cpp/emsdk
cd ~/.cache/sonica-cpp/emsdk
./emsdk install 7.0.1 && ./emsdk activate 7.0.1
source ./emsdk_env.sh
cd -

# 2. The small audio-only FFmpeg for wasm (about 4 minutes with 2 jobs)
FFMPEG_WORK=~/.cache/sonica-cpp/ffwork-wasm JOBS=2 cmake/ffmpeg/build-ffmpeg.sh wasm ~/.cache/sonica-cpp/ffmpeg-wasm

# 3. Configure, build, test
emcmake cmake -S . -B build-wasm -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DFFMPEG_ROOT=$HOME/.cache/sonica-cpp/ffmpeg-wasm
cmake --build build-wasm -j2
ctest --test-dir build-wasm --output-on-failure
```

Without FFmpeg: `emcmake cmake -S . -B build-wasm-noff -G Ninja -DCMAKE_BUILD_TYPE=Release -DSONICA_WITH_FFMPEG=OFF`.
That still builds `sonica-dsp.wasm` and a small `sonica-engine` module without decoding.

`emcmake` points ctest at emsdk's own Node (24.19.0 with emsdk 7.0.1). CMake 4.3.0 warns that it "does not support
emscripten shared libraries"; Sonica builds no shared libraries, so the warning doesn't matter.

### The tests (ctest, under Node)

| Test | What it proves |
| --- | --- |
| `dsp_golden` | The C++ golden test (`tests/dsp_golden_test.cpp`) compiled to wasm: all 24 chain cases, the 4 resampler cases, dither and 287 EQ facts against the Kotlin. |
| `web_worklet_golden` | `sonica-worklet.js` itself, with `sonica-dsp.wasm`, settings sent as port messages, 128-frame planar blocks: 21 chain cases against the Kotlin, **every bit** (the 3 AutoEQ cases need a headphone-correction C API that doesn't exist yet). Also the layout, the presets, both ways of handing in the wasm, and that bad settings are refused. |
| `web_engine` | The full engine module starts, reports its FFmpeg, and decodes a WAV from Emscripten's file system. |
| `decoder` | `tests/decoder_test.cpp` compiled to wasm: sample-exact decoding, seeking, fold-down, stems. |

WebAssembly maths is exactly specified and the maths library is compiled into the module, so the web build gives
the same bits in every browser; `web_worklet_golden` therefore demands exact bits (`--allow-rounding` relaxes it to
the C++ test's 1.2e-7).

### In a browser

```sh
python3 -m http.server -d . 8000        # from the repository root
```

- Golden test in the real browser: http://localhost:8000/apps/web/test/browser_golden.html (renders offline,
  nothing reaches the speakers; the title becomes PASS or FAIL).
- Demo: http://localhost:8000/build-wasm/apps/web/dist/demo/

`localhost` counts as a secure context, which AudioWorklet needs.

## Inside Jellyfin, later

Not deployed yet. The plan: the files in `dist/` (`sonica-dsp.wasm`, `sonica-worklet.js`, `sonica-dsp.js` and, once
the web player decodes with it, `sonica-engine.js`/`.wasm`) go next to the Sonica web app in Jellyfin's web folder,
served at `/web/sonica/`. The app's page imports `/web/sonica/sonica-dsp.js` and calls
`createSonicaNode(ctx)`; the wasm and worklet are found next to it. No special headers are needed: there's no
`SharedArrayBuffer`, so no COOP/COEP, and the worklet compiles the bytes itself, so the `.wasm` MIME type doesn't
matter.

**Important:** browsers only offer AudioWorklet on secure pages: HTTPS, or `localhost`. A Jellyfin opened over
plain HTTP on a LAN address (`http://192.168.x.x:8096`) has no `audioContext.audioWorklet`, so the web player needs
a fallback there (see below).

## Not done yet

- **Fallback for plain-HTTP pages** (no AudioWorklet): for example a `ScriptProcessorNode` running the same
  `sonica-dsp.wasm` on the main thread (same bits, but it can stutter when the page is busy), or today's Web Audio
  filter graph.
- **Headphone correction (AutoEQ)** isn't in the C API (`sonica_sound_settings` has no profile), so the web can't
  apply it yet; the 3 AutoEQ golden cases are only checked by the C++ test.
- **The web player's decode path**: `sonica-engine` only proves the engine and FFmpeg build and decode for the web.
  Feeding decoded songs into the worklet (instead of `<audio>` -> `MediaElementSource`), gapless playback, Automix
  and the resampler come with the engine's player API.
- `sonica-engine.wasm` isn't size-optimised (FFmpeg at -O3, no `-Oz`, `<regex>` in the decoder).
- Wiring into the Sonica web app and deploying to Jellyfin.
- Tested in Chromium 156 and Node only; not yet in Firefox or Safari.
- The demo was loaded and its node checked in a browser, but nobody has listened to it yet.

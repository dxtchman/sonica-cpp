# Identical sound: translating the Kotlin sound code to C++

The same song with the same settings must come out of Sonica with the same samples on every device: Android,
iPhone, Windows, Mac, Linux and the web. The reference is the current Kotlin app. Its sound code is translated to
C++ line by line, and a test proves the C++ gives the same numbers as the original Kotlin.

This page is the rulebook for that translation. Follow it for every piece of sound code that comes over from the
Kotlin (`Dsp.kt`, `Resample.kt` so far; `AutomixCore.kt`, `RoomTune.kt`, `Spectrum.kt`, `DjDsp.kt`,
`DjEngine.kt` and `AnalysisCore.kt` next).

**In short:** same operations, same order, same precision; Kotlin's rounding through `kt.hpp`; no compiler
shortcuts; never flush tiny numbers to zero; and the golden test must stay green.

## How it's checked

| Piece | Where | What it does |
|---|---|---|
| The original | `tests/reference/kotlin/original/` | Unchanged copies of the app's Kotlin (`Dsp.kt`, `Resample.kt`, `AutoEqFormat.kt`, `RoomTune.kt`). `SOURCE_COMMIT` names the app commit they came from. |
| The generator | `tests/reference/kotlin/gen/GoldenGen.kt` | Runs the original on fixed test signals (low, middle and high tones, a sweep, noise and clicks) and writes the results. |
| The test cases | `tests/golden/chain_scenarios.txt` | One sound-chain case per line. The Kotlin generator **and** the C++ test both read this file, so both run exactly the same settings. |
| The golden files | `tests/golden/` | What the Kotlin produced: `*.f32` (32-bit float samples) and `*.i32` (whole numbers), little-endian, listed in `manifest.txt`; `eqmath.txt` holds the EQ maths facts (filter coefficients, response curves, presets, labels). |
| The C++ test | `tests/dsp_golden_test.cpp` | Runs the C++ on the same signals and settings and compares every number. For samples it reports how many are bit-identical and the largest difference. |
| CI | `kotlin-reference` job in `.github/workflows/ci.yml` | Re-creates the golden files from the original Kotlin (Kotlin 2.0.21, Java 17), runs the C++ test against them, and reports whether the committed files are byte-identical to the fresh ones. |

What the test allows:

| Check | Allowed difference |
|---|---|
| The flat and bit-perfect chain cases | none: the output must be the input, bit for bit |
| Dither and the plain 16/24/32-bit conversions | none |
| Built-in frequencies and widths (`old32`, `iso31`, `defaultQ`) and the labels (`freqLabel`, `oneDecimal`) | none |
| Sound-chain samples | 1.2e-7 (about one step of a 24-bit sample) |
| Resampler samples | 1e-6 |
| Filter coefficients | 1e-13 relative |
| Filter magnitude at a frequency | 1e-9 relative |
| Prevent clipping's turn-down (`guardDb`) | 1e-5 dB |
| Response curves (`responseDb`) | 1e-4 dB |
| Presets stretched to 15/31 bands, parsed band lists | 1e-6 |

The tolerances exist only for the maths library (see [sin, cos, pow](#5-sin-cos-pow-and-the-maths-library)), and
for numbers that went through text in `eqmath.txt`. **On Linux everything is 100% bit-identical today**: all 24
chain cases, the 4 resampler cases, dither and all 287 EQ facts.

## The rules

### 1. Same operations, same order

Floating-point maths is not ordinary maths: `(a + b) + c` and `a + (b + c)` can differ in the last bit, and so
can `x / 3.0` and `x * (1.0 / 3.0)`. Without fast-math the compiler never reorders anything, so **the order in
the source is the order that runs**, and it must be the Kotlin's order.

Kotlin (`Dsp.kt`):

```kotlin
val y = k[0] * v + s[j]
s[j] = k[1] * v - k[3] * y + s[j + 1]
s[j + 1] = k[2] * v - k[4] * y
v = y
```

C++ (`sound_chain.cpp`):

```cpp
const double y = k[0] * v + s[j];
s[j] = k[1] * v - k[3] * y + s[j + 1];
s[j + 1] = k[2] * v - k[4] * y;
v = y;
```

Changes that look harmless but are not:

- "Simplifying" algebra: merging constants, writing `a * (b * c)` for `a * b * c` (Kotlin and C++ both mean
  `(a * b) * c`), dividing by multiplying with a precomputed reciprocal, `exp(x * ln10)` for `pow(10, x)`.
- Precomputing something once (say `1.0 / sampleRate`) that the Kotlin computes where it uses it.
- Summing in a different order: `std::accumulate` or `std::reduce` in place of a loop, SIMD intrinsics, splitting
  a sum over threads, or swapping two loops when one of them adds things up.
- Skipping work is fine when it gives the same operations on the same values. The C++ chain walks a list of the
  active EQ bands where the Kotlin loops over all bands with `if (!active[i]) continue`: the same filters, in the
  same order.

### 2. Float where Kotlin has Float, double where it has Double

| Kotlin | C++ |
|---|---|
| `Float`, `FloatArray` | `float`, `float[]` / `std::vector<float>` / `std::array<float, N>` |
| `Double`, `DoubleArray` | `double`, ... |
| `Int`, `Long` | `int32_t` (or `int`, which is 32-bit everywhere Sonica runs), `int64_t` |
| `1.5` / `1.5f` / `1` | `1.5` / `1.5f` / `1`: copy the literal's type exactly |
| `x.toFloat()`, `x.toDouble()` | `static_cast<float>(x)`, `static_cast<double>(x)` |

Mixed arithmetic promotes the same way in both languages (`Float * Double` is a `Double`, `Float * Int` is a
`Float`, `Int / Int` is whole-number division). The difference is that **C++ narrows silently** where Kotlin
needs an explicit `.toFloat()`: assigning a `double` expression to a `float` variable or array element compiles
without a word in C++. Put a `static_cast<float>` exactly where the Kotlin has `.toFloat()`, and don't store a
value in a `float` that the Kotlin keeps as a `Double` (or the other way round) "because it's enough". For
example the echo buffer is a `FloatArray` in the Kotlin, so the C++ writes
`buf[echoPos_] = static_cast<float>(v * send + d * 0.55);` and reads it back into a `double`, as the Kotlin does.

**Kotlin's `Float` maths functions work in double.** On the JVM, `kotlin.math.sin(x: Float)` is
`Math.sin(x.toDouble()).toFloat()`, and the same goes for `cos`, `exp`, `ln`, `log10`, `pow` and the rest. C++'s
`std::sin(float)` calls the single-precision `sinf`, which gives different answers. So translate
`sin(f)` as `static_cast<float>(std::sin(static_cast<double>(f)))`; `kt::lnf` already does this for `ln`.

### 3. Kotlin's number rules: `kt.hpp`

C++'s own conversions round differently from Kotlin's and are undefined for numbers out of range (x86 and ARM
then give different answers). `engine/include/sonica/kt.hpp` copies Kotlin's rules; translated code uses only
these:

| Kotlin | C++ | Rule |
|---|---|---|
| `d.toInt()`, `f.toInt()` | `kt::toInt` | toward zero; NaN is 0; out of range saturates at the Int limits |
| `d.roundToInt()`, `f.roundToInt()` | `kt::roundToInt` | to the nearest, **halves toward +infinity** (Java's `Math.round`: -2.5 becomes -2; `std::lround` would give -3), saturating; the float version is done in float, as Java does |
| `d.roundToLong()` | `kt::roundToLong` | the same for 64-bit |
| `x.coerceIn(lo, hi)` | `kt::coerceIn` | Kotlin throws when `lo > hi`; the helper doesn't check, so only use it where the Kotlin's range is valid |
| `ln(f)` (Float) | `kt::lnf` | in double, rounded to float |
| `PI` | `kt::PI` | the same double |

Other Kotlin rules to keep in mind:

- `kotlin.math.round(x)` is **round-half-even** (`Math.rint`), unlike `roundToInt()` and unlike `std::round`
  (half away from zero). Translate it as `std::nearbyint` (the default rounding mode is to-nearest-even).
- `Int` arithmetic wraps around on overflow in Kotlin; in C++ signed overflow is undefined. Use `uint32_t` (or
  `int64_t`) where the Kotlin relies on wrapping. `ushr` is a shift of an unsigned value. The dither's random
  numbers are the Kotlin's xorshift on a `uint32_t` with the same seed, so the sequence is the same.
- `%` truncates in both languages (`-7 % 3` is `-1`); Kotlin's `mod()` is floored and needs its own code.
- `maxOf`/`minOf`/`max`/`min` on Float or Double follow `Math.max`/`Math.min`: NaN wins, and `-0.0` counts as
  smaller than `0.0`. `std::max`/`std::min` return the first argument when the two compare equal or unordered.
  For ordinary numbers they agree; if a translated path can see NaN or signed zeros, add a helper to `kt.hpp`.
  `coerceAtLeast(lo)` is `if (x < lo) lo else x`: write exactly that.
- Labels and numbers shown as text are built with whole-number maths (`oneDecimal`, `freqLabel`), never
  `printf("%.1f")`, whose rounding is different. The test checks the labels character by character.

### 4. No compiler shortcuts

All sound code is compiled with the flags on the `sonica_strict_fp` target in `engine/CMakeLists.txt`:

| Compiler | Flags | Why |
|---|---|---|
| GCC, Clang (Linux, Android, Apple, Emscripten) | `-ffp-contract=off` | No fused multiply-add. A fused `a * b + c` rounds once instead of twice, so it gives a different last bit. Clang fuses within an expression by default and GCC fuses anywhere by default in C++, on every processor that has the instruction: every ARM64 phone and Apple Silicon Mac, and x86 with FMA. The JVM never fuses (only an explicit `Math.fma` does). |
| | `-fno-fast-math` | No reordering, no approximate reciprocals or square roots, NaN and infinity kept, and no flush-to-zero. |
| GCC, Clang on 32-bit x86 | `-msse2 -mfpmath=sse` | Doubles are 64-bit, not the old x87's 80-bit. |
| MSVC (Windows) | `/fp:precise` | Strict IEEE maths. Visual Studio 2022 fuses only with `/fp:contract`, which is never set, and plain x64 code has no FMA instruction anyway. |

- `sonica_dsp` links `sonica_strict_fp` as **PUBLIC**, so everything built on it (the engine, the tests,
  `sonica-play`, the Android JNI library, the web build) is compiled with these flags too. New sound code must go
  into `sonica_dsp`, or into a target that links `sonica::strict_fp`.
- **Never** add `-ffast-math`, `-Ofast`, `-funsafe-math-optimizations`, `-fassociative-math` or
  `-freciprocal-math` to anything that compiles sound code. GCC's fast-math also links `crtfastmath.o`, which
  turns flush-to-zero on for the whole program at start-up.
- Debug and Release give the same numbers: without fast-math the optimizer may vectorize, but it never changes a
  result.
- Since Java 17 all JVM floating-point is strict IEEE 754, so the Kotlin side has no shortcuts of its own to
  match.

### 5. sin, cos, pow and the maths library

IEEE 754 requires `+ - * /` and `sqrt` to be correctly rounded, so they give the same bits everywhere. `sin`,
`cos`, `tan`, `exp`, `log` and `pow` are not: the JVM, glibc (Linux), Apple's libm, Microsoft's runtime, Android's
bionic and Emscripten's musl can each be one unit off in the last place for some inputs. (The original app has the
same property: on Android, Kotlin's `Math.sin` uses Android's own maths library.)

In the sound code these functions only design things: filter coefficients (once per settings change), the
resampler's sinc table, the limiter's release, the crossfeed constant, gains from dB (`pow(10, dB / 20)`). A
one-ulp difference there is about 1e-16 of the value, far below a float sample's resolution (about 6e-8 near
full scale), so the output almost always rounds to the same float, and at worst to the next one. That is why the
sample comparisons allow one 24-bit step (1.2e-7) and the coefficient comparisons 1e-13 relative, while
everything that doesn't touch these functions must be exact.

On Linux, glibc and the JVM agree on every value the tests produce. If another platform ever shows a difference
above the tolerance, don't loosen the tolerance: find the function, and make every C++ build compute it the same
way (for example one portable implementation used everywhere, or a precomputed table).

Never use the single-precision versions (`sinf`, `powf`, `std::sin(float)`): see rule 2.

### 6. Never flush tiny numbers to zero

When the music gets quiet, filter states decay into "denormal" numbers, tiny values below the normal float range.
The JVM keeps them; so must the engine. Flushing them to zero (FTZ/DAZ) is a common speed trick, and it changes
the output.

- No `_MM_SET_FLUSH_ZERO_MODE`, `_MM_SET_DENORMALS_ZERO_MODE`, `_controlfp(_DN_FLUSH, ...)`, `fesetenv` tricks or
  fast-math (see rule 4) on any thread that runs sound code.
- **miniaudio flushes denormals inside its audio callback by default** (`ma_disable_denormals` on x86, x64 and
  MSVC, unless `ma_device_config.noDisableDenormals` is set). Today Sonica's callback only copies finished samples
  out of a ring buffer, so no sound maths runs there and this doesn't matter. If any sound processing ever moves
  into the callback, set `noDisableDenormals = MA_TRUE` in `engine/src/output/audio_output.cpp` first.

### 7. The rest of the checklist

- Arrays start at zero in Kotlin (`FloatArray(n)`); in C++ give every array and member an explicit initial value.
- The golden files are little-endian, as is every platform Sonica runs on.
- Keep the Kotlin's names, structure and comments where possible, and start each translated file with where it
  came from (`// Translated from shared/common/com/andy/sonica/Dsp.kt (class SoundChain).`), so the two can be
  read side by side.

## Adding a sound-chain test case

1. Add a line to `tests/golden/chain_scenarios.txt`, for example
   `name=loud_pop eq=on preset=Pop bands=31 gain=2 guard=off`. The keys are explained at the top of the file.
   Both the Kotlin generator and the C++ test read this file.
2. If the case needs something new (a new key, a new effect pattern), add it to **both** sides the same way:
   `parseCases`, `Case.settings()` and `runChain` in `GoldenGen.kt`, and `Case` / `parseCases` / `runChain` in
   `dsp_golden_test.cpp`. Checks that aren't sound-chain cases go into `main` and `eqMathFacts` on both sides.
3. Re-create the golden files from the original Kotlin:

   ```sh
   tests/reference/kotlin/generate.sh          # writes tests/golden; prints "Wrote N files and M facts"
   ```

   It needs Java 17 and either `kotlinc` 2.0.21 on the PATH or the Sonica app's Gradle caches (`~/.gradle`),
   which already hold that compiler. It compiles in `$TMPDIR/sonica-kotlin-golden`: on a machine where `/tmp` is in
   memory, point `TMPDIR` at a folder on disk.
4. Build and run the test:

   ```sh
   cmake --build build && ctest --test-dir build --output-on-failure
   build/tests/sonica_dsp_golden_test tests/golden    # the full list, case by case
   ```

5. Commit `chain_scenarios.txt` together with **every** file in `tests/golden` that changed (the new
   `chain_<name>.f32`, `manifest.txt`, `eqmath.txt`). CI's `kotlin-reference` job re-creates the files and warns
   if the committed ones don't match.

## When the app's sound code changes

1. Copy the changed Kotlin files, unchanged, from the app into `tests/reference/kotlin/original/`, and put the
   app's commit in `SOURCE_COMMIT`.
2. Re-create the golden files (`generate.sh`). The C++ test now fails where the Kotlin changed.
3. Translate the change into the C++ following the rules above until the test is green again.
4. Commit the copies, the golden files and the C++ together.

## Translating a new Kotlin file

1. Copy the original into `tests/reference/kotlin/original/` (if it isn't there yet) and note its commit.
2. Extend `GoldenGen.kt` to run it on test signals and write what it produces (`writeF32` / `writeI32` add each
   file to `manifest.txt`; `num` / `str` add facts to `eqmath.txt`).
3. Translate it into `engine/src/...`, in a target that links `sonica::strict_fp`.
4. Add the comparison to `dsp_golden_test.cpp` (or a new test next to it) and regenerate. The goal is 100%
   bit-identical on Linux, with a tolerance only where rule 5 applies.

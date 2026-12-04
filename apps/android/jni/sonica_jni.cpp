// libsonica.so: the Sonica engine for the Android app, reached from Kotlin through JNI.
//
// The Kotlin side is apps/android/kotlin/com/andy/sonica/engine/SonicaNative.kt. Every function below is one
// `@JvmStatic external fun` there, with the same name and the same arguments in the same order. The constants
// (settings layout, error codes) are written in both files; SonicaNative checks settingsLayout() against its own
// copy when the library loads, so a mismatched .so and Kotlin file fail loudly instead of sounding wrong.
//
// What the app does with it: its Media3 AudioProcessor (EqProcessor in Equalizer.kt) hands every buffer ExoPlayer
// decodes to chainProcessPcm16(), which turns the 16-bit samples into floats, runs them through the engine's sound
// chain and hands them back as 16-bit, dithered only when the sound was changed. That is exactly what EqProcessor
// does in Kotlin today, step for step and with the same arithmetic, so the phone sounds like every other platform.
//
// Rules this file keeps:
//   - No allocation and no copying while sound plays. ByteBuffers are read and written where they are
//     (GetDirectBufferAddress), FloatArrays through GetPrimitiveArrayCritical. The float scratch space that 16-bit
//     samples need lives in the chain handle and only grows when a bigger buffer than ever before arrives (as the
//     Kotlin processor's own arrays do).
//   - Nothing throws into Java on the sound path: bad arguments come back as negative error codes (ERR_*), which
//     the Kotlin wrapper turns into exceptions.
//   - Threads: configure / process / flush / isTransparent run on the thread that plays the sound (ExoPlayer's
//     playback thread). chainSetFx may be called from any thread (the Automix blend runs on the main thread): the
//     values are handed over without a lock on the sound thread and picked up at the start of the next process
//     call. chainFree only once nothing can call the chain any more.
//
// Why the sound chain is reached through the engine's C++ classes and not the C API (sonica.h): the C API does not
// have three things this processor needs to sound identical to the Kotlin one yet: whether the last buffer was
// changed (dither only then), the AutoEQ headphone correction, and a guard figure that includes that correction.
// The C API is used for what it does have (version, presets). apps/android/README.md has the C API additions that
// would let this file use it throughout.

#include <jni.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <limits>
#include <mutex>
#include <new>
#include <string>
#include <vector>

#include "sonica/dsp/dither.hpp"
#include "sonica/dsp/eq_math.hpp"
#include "sonica/dsp/sound_chain.hpp"
#include "sonica/dsp/sound_settings.hpp"
#include "sonica/engine_info.hpp"
#include "sonica/kt.hpp"
#include "sonica/sonica.h"
#ifdef SONICA_HAS_FFMPEG
#include "sonica/decoder.hpp"
#endif

#define SONICA_JNI(ret, name) extern "C" JNIEXPORT ret JNICALL Java_com_andy_sonica_engine_SonicaNative_##name

namespace {

using sonica::Dither;
using sonica::SoundChain;
using sonica::SoundSettings;

// ---------------------------------------------------------------------------------------------- settings layout

// All of SoundSettings in one float array, so configuring a chain is one JNI call with no objects to pick apart.
// Booleans are 0 or 1 and counts whole numbers, so every value arrives exactly. The same layout is written in
// SonicaNative.kt (S_*).
namespace S {
constexpr int VERSION = 1;
constexpr int EQ_ON = 0;
constexpr int BAND_COUNT = 1;  // how many of BANDS/FREQS/QS are used (the smallest of the three array sizes)
constexpr int BASS = 2;
constexpr int TREBLE = 3;
constexpr int PREAMP = 4;
constexpr int AUTO_HEADROOM = 5;
constexpr int REPLAY_GAIN_DB = 6;
constexpr int MONO = 7;
constexpr int BALANCE = 8;
constexpr int WIDTH = 9;
constexpr int CROSSFEED = 10;
constexpr int VOCALS = 11;
constexpr int BIT_PERFECT = 12;
constexpr int CORRECTION_ON = 13;     // a headphone correction profile is in use (even one with no filters)
constexpr int CORRECTION_PREAMP = 14;
constexpr int CORRECTION_COUNT = 15;  // how many filters it has
constexpr int MAX_BANDS = sonica::EqMath::MAX_BANDS;            // 32
constexpr int MAX_FILTERS = sonica::AutoEqFormat::MAX_FILTERS;  // 16
constexpr int BANDS = 16;
constexpr int FREQS = BANDS + MAX_BANDS;
constexpr int QS = FREQS + MAX_BANDS;
/** MAX_FILTERS groups of 4: type (0 peaking "PK", 1 low shelf "LSC", 2 high shelf "HSC"), fc Hz, gain dB, q. */
constexpr int CORRECTION = QS + MAX_BANDS;
constexpr int SIZE = CORRECTION + MAX_FILTERS * 4;
static_assert(SIZE == 176, "the settings layout changed: change SonicaNative.kt the same way");
} // namespace S

// Error codes, the same as SonicaNative.ERR_*.
constexpr jint ERR_HANDLE = -1;  // no chain (0, or already freed)
constexpr jint ERR_ARGS = -2;    // channels not 1..8, or frames or a position negative
constexpr jint ERR_BUFFER = -3;  // not a direct buffer / array, or too small for the frames asked for
constexpr jint ERR_ALIGN = -4;   // samples not on a 2-byte (16-bit) or 4-byte (float) boundary
constexpr jint ERR_VIZ = -5;     // the visualizer array is shorter than frames

constexpr int kMaxChannels = 8;
/** Scratch floats made up front: 8192 frames of stereo, more than ExoPlayer's usual buffers. */
constexpr size_t kInitialScratch = 16384;

int countOf(float v, int hi) { return std::clamp(sonica::kt::toInt(v), 0, hi); }

const char* filterType(float code) {
    switch (sonica::kt::toInt(code)) {
    case 1: return "LSC";
    case 2: return "HSC";
    default: return "PK";
    }
}

/** The packed array into s. Reuses s's storage: after the first time this allocates nothing (except when the
 *  headphone correction is switched on again after being off). */
void unpack(const float* p, SoundSettings& s) {
    s.eqOn = p[S::EQ_ON] != 0.0f;
    const int n = countOf(p[S::BAND_COUNT], S::MAX_BANDS);
    s.bands.assign(p + S::BANDS, p + S::BANDS + n);
    s.freqs.assign(p + S::FREQS, p + S::FREQS + n);
    s.qs.assign(p + S::QS, p + S::QS + n);
    s.bass = p[S::BASS];
    s.treble = p[S::TREBLE];
    s.preamp = p[S::PREAMP];
    s.autoHeadroom = p[S::AUTO_HEADROOM] != 0.0f;
    s.replayGainDb = p[S::REPLAY_GAIN_DB];
    s.mono = p[S::MONO] != 0.0f;
    s.balance = p[S::BALANCE];
    s.width = p[S::WIDTH];
    s.crossfeed = p[S::CROSSFEED] != 0.0f;
    s.vocals = p[S::VOCALS];
    s.bitPerfect = p[S::BIT_PERFECT] != 0.0f;
    if (p[S::CORRECTION_ON] != 0.0f) {
        if (!s.correction) {
            s.correction.emplace();
            s.correction->filters.reserve(S::MAX_FILTERS);
        }
        auto& c = *s.correction;
        c.preamp = p[S::CORRECTION_PREAMP];
        const int m = countOf(p[S::CORRECTION_COUNT], S::MAX_FILTERS);
        c.filters.resize(static_cast<size_t>(m));
        for (int i = 0; i < m; i++) {
            const float* f = p + S::CORRECTION + i * 4;
            auto& out = c.filters[static_cast<size_t>(i)];
            out.type = filterType(f[0]);  // short enough to live inside the string: no allocation
            out.fc = f[1];
            out.gain = f[2];
            out.q = f[3];
        }
    } else {
        s.correction.reset();
    }
}

/** Reads a packed settings array from Java (S::SIZE floats). False if it is missing or too short. */
bool readSettings(JNIEnv* env, jfloatArray a, float (&p)[S::SIZE]) {
    if (!a || env->GetArrayLength(a) < S::SIZE) return false;
    env->GetFloatArrayRegion(a, 0, S::SIZE, p);
    return true;
}

// ---------------------------------------------------------------------------------------------- the chain handle

struct JniChain {
    SoundChain chain;
    Dither dither;
    /** The settings last given, kept so the next configure reuses their storage. */
    SoundSettings settings;
    /** 16-bit samples as floats (processed in place), and the stereo result of 4-channel karaoke stems. */
    std::vector<float> work;
    std::vector<float> work2;

    // Automix effects, handed over from any thread: a sequence lock (odd while being written).
    std::mutex fxWriter;
    std::atomic<uint32_t> fxSeq{0};
    std::atomic<float> fx[5]{0.0f, 0.0f, 0.0f, 250.0f, 1.0f};  // low cut, high-pass Hz, echo send, echo ms, dry
    uint32_t fxSeen = 0;

    JniChain() {
        settings.bands.reserve(S::MAX_BANDS);
        settings.freqs.reserve(S::MAX_BANDS);
        settings.qs.reserve(S::MAX_BANDS);
        work.resize(kInitialScratch);
    }

    void setFx(const float (&v)[5]) {
        std::lock_guard<std::mutex> lock(fxWriter);
        const uint32_t s = fxSeq.load(std::memory_order_relaxed);
        fxSeq.store(s + 1, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);
        for (int i = 0; i < 5; i++) fx[i].store(v[i], std::memory_order_relaxed);
        fxSeq.store(s + 2, std::memory_order_release);
    }

    /** On the sound thread: takes the newest effect values, if any arrived whole. Never waits. */
    void takeFx() {
        const uint32_t s1 = fxSeq.load(std::memory_order_acquire);
        if (s1 == fxSeen || (s1 & 1u)) return;
        float v[5];
        for (int i = 0; i < 5; i++) v[i] = fx[i].load(std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_acquire);
        if (fxSeq.load(std::memory_order_relaxed) != s1) return;  // changed while reading: next call takes it
        chain.fxLowCut = v[0];
        chain.fxHighpassHz = v[1];
        chain.fxEchoSend = v[2];
        chain.fxEchoMs = v[3];
        chain.fxDry = v[4];
        fxSeen = s1;
    }

    /** At least n floats of v (grows only past the largest buffer so far). */
    static float* room(std::vector<float>& v, size_t n) {
        if (v.size() < n) v.resize(n);
        return v.data();
    }
};

JniChain* chainOf(jlong h) { return reinterpret_cast<JniChain*>(static_cast<intptr_t>(h)); }

/** The address pos bytes into a direct buffer that has at least bytes more after it, or null. */
uint8_t* directAt(JNIEnv* env, jobject buf, jint pos, int64_t bytes) {
    if (!buf) return nullptr;
    auto* base = static_cast<uint8_t*>(env->GetDirectBufferAddress(buf));
    const jlong cap = env->GetDirectBufferCapacity(buf);
    if (!base || cap < 0 || static_cast<int64_t>(pos) + bytes > static_cast<int64_t>(cap)) return nullptr;
    return base + pos;
}

/** The chain may write over its input only when the output starts at the same place and the channel count stays
 *  the same; any other overlap needs the input copied first. */
bool mustCopy(const void* in, size_t inBytes, const void* out, size_t outBytes, bool sameCount) {
    const auto a = reinterpret_cast<uintptr_t>(in);
    const auto b = reinterpret_cast<uintptr_t>(out);
    const bool overlap = a < b + outBytes && b < a + inBytes;
    return overlap && !(a == b && sameCount);
}

/** What the visualizer is fed, one value per frame: the output's mid (left and right averaged), as in Kotlin. */
void vizFrom(const float* out, int ch, int frames, float* viz) {
    if (ch >= 2) {
        for (int f = 0, i = 0; f < frames; f++, i += ch) viz[f] = (out[i] + out[i + 1]) * 0.5f;
    } else {
        std::memcpy(viz, out, sizeof(float) * static_cast<size_t>(frames));
    }
}

void writeViz(JNIEnv* env, jfloatArray viz, const float* out, int ch, int frames) {
    if (!viz || frames == 0) return;
    auto* v = static_cast<float*>(env->GetPrimitiveArrayCritical(viz, nullptr));
    if (!v) return;
    vizFrom(out, ch, frames, v);
    env->ReleasePrimitiveArrayCritical(viz, v, 0);
}

/** Checks shared by every process call. Returns 0 or an ERR_* code; outCh is what the chain will hand back. */
jint checkArgs(JNIEnv* env, JniChain* c, jint inPos, jint outPos, jint channels, jint frames, jfloatArray viz, int& outCh) {
    if (!c) return ERR_HANDLE;
    if (channels < 1 || channels > kMaxChannels || frames < 0 || inPos < 0 || outPos < 0) return ERR_ARGS;
    if (viz && env->GetArrayLength(viz) < frames) return ERR_VIZ;
    outCh = channels == 4 ? 2 : channels;
    return 0;
}

// ---------------------------------------------------------------------------------------------- strings

/** Java's UTF-16 to real UTF-8 (GetStringUTFChars gives "modified" UTF-8, which mangles emoji in file names). */
[[maybe_unused]] std::string toUtf8(JNIEnv* env, jstring js) {
    std::string out;
    if (!js) return out;
    const jsize n = env->GetStringLength(js);
    const jchar* s = env->GetStringChars(js, nullptr);
    if (!s) return out;
    out.reserve(static_cast<size_t>(n) + 8);
    for (jsize i = 0; i < n; i++) {
        uint32_t cp = s[i];
        if (cp >= 0xD800 && cp <= 0xDBFF && i + 1 < n && s[i + 1] >= 0xDC00 && s[i + 1] <= 0xDFFF) {
            cp = 0x10000 + ((cp - 0xD800) << 10) + (s[i + 1] - 0xDC00);
            i++;
        } else if (cp >= 0xD800 && cp <= 0xDFFF) {
            cp = 0xFFFD;
        }
        if (cp < 0x80) {
            out += static_cast<char>(cp);
        } else if (cp < 0x800) {
            out += static_cast<char>(0xC0 | (cp >> 6));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            out += static_cast<char>(0xE0 | (cp >> 12));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else {
            out += static_cast<char>(0xF0 | (cp >> 18));
            out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        }
    }
    env->ReleaseStringChars(js, s);
    return out;
}

/** UTF-8 to a Java string (NewStringUTF would reject 4-byte characters). Bad bytes become U+FFFD. */
jstring toJava(JNIEnv* env, const std::string& s) {
    std::u16string u;
    u.reserve(s.size());
    for (size_t i = 0; i < s.size();) {
        const auto b = static_cast<unsigned char>(s[i]);
        uint32_t cp;
        size_t len;
        if (b < 0x80) { cp = b; len = 1; }
        else if ((b >> 5) == 0x6) { cp = b & 0x1F; len = 2; }
        else if ((b >> 4) == 0xE) { cp = b & 0x0F; len = 3; }
        else if ((b >> 3) == 0x1E) { cp = b & 0x07; len = 4; }
        else { u += u'�'; i++; continue; }
        if (i + len > s.size()) { u += u'�'; break; }
        bool ok = true;
        for (size_t k = 1; k < len; k++) {
            const auto c = static_cast<unsigned char>(s[i + k]);
            if ((c >> 6) != 0x2) { ok = false; break; }
            cp = (cp << 6) | (c & 0x3F);
        }
        if (!ok) { u += u'�'; i++; continue; }
        i += len;
        if (cp >= 0x10000) {
            cp -= 0x10000;
            u += static_cast<char16_t>(0xD800 + (cp >> 10));
            u += static_cast<char16_t>(0xDC00 + (cp & 0x3FF));
        } else {
            u += static_cast<char16_t>(cp);
        }
    }
    return env->NewString(reinterpret_cast<const jchar*>(u.data()), static_cast<jsize>(u.size()));
}

} // namespace

// ================================================================================================ the library

/** "0.1.0" */
SONICA_JNI(jstring, version)(JNIEnv* env, jclass) { return toJava(env, sonica_version()); }

/** "sonica 0.1.0; ffmpeg 8.1.3; output miniaudio", for an About screen and bug reports. */
SONICA_JNI(jstring, buildInfo)(JNIEnv* env, jclass) {
    const auto info = sonica::engineInfo();
    std::string s = "sonica " + info.version;
    s += info.ffmpeg ? "; ffmpeg " + info.ffmpegVersion : "; no ffmpeg";
    s += info.output ? "; output miniaudio" : "; no output";
    return toJava(env, s);
}

/** {layout version, size, bands offset, freqs offset, qs offset, correction offset, max bands, max filters}. */
SONICA_JNI(jintArray, settingsLayout)(JNIEnv* env, jclass) {
    const jint v[8] = {S::VERSION, S::SIZE, S::BANDS, S::FREQS, S::QS, S::CORRECTION, S::MAX_BANDS, S::MAX_FILTERS};
    jintArray a = env->NewIntArray(8);
    if (a) env->SetIntArrayRegion(a, 0, 8, v);
    return a;
}

// ---------------------------------------------------------------------------------------------- presets and EQ

SONICA_JNI(jint, presetCount)(JNIEnv*, jclass) { return sonica_preset_count(); }

SONICA_JNI(jstring, presetName)(JNIEnv* env, jclass, jint preset) { return toJava(env, sonica_preset_name(preset)); }

SONICA_JNI(jstring, presetGroup)(JNIEnv* env, jclass, jint preset) { return toJava(env, sonica_preset_group(preset)); }

/** Built-in preset number preset, stretched to a 10-, 15- or 31-band EQ, into out (dB). Returns the band count, or
 *  -1 for a bad preset or band count or an out array that is too short. */
SONICA_JNI(jint, presetValues)(JNIEnv* env, jclass, jint preset, jint bandCount, jfloatArray out) {
    sonica_sound_settings s;
    if (!out || sonica_settings_preset(&s, preset, bandCount) != 0) return -1;
    if (env->GetArrayLength(out) < s.band_count) return -1;
    env->SetFloatArrayRegion(out, 0, s.band_count, s.bands);
    return s.band_count;
}

/** How far "Prevent clipping" turns the sound down for these settings (0 or negative dB). NaN for a bad array. */
SONICA_JNI(jfloat, guardDb)(JNIEnv* env, jclass, jfloatArray settings, jdouble sampleRate) {
    float p[S::SIZE];
    if (!readSettings(env, settings, p)) return std::numeric_limits<float>::quiet_NaN();
    SoundSettings s;
    unpack(p, s);
    return sonica::EqMath::guardDb(s, sampleRate);
}

/** The EQ curve in dB at each frequency of hz, into out, for drawing it (eq: the bands and shelves; correction:
 *  the headphone correction). Returns how many points were written, or -1 for bad arrays. */
SONICA_JNI(jint, responseDb)(JNIEnv* env, jclass, jfloatArray settings, jfloatArray hz, jfloatArray out,
                             jdouble sampleRate, jboolean eq, jboolean correction) {
    float p[S::SIZE];
    if (!readSettings(env, settings, p) || !hz || !out) return -1;
    const jsize n = env->GetArrayLength(hz);
    if (env->GetArrayLength(out) < n) return -1;
    SoundSettings s;
    unpack(p, s);
    std::vector<float> f(static_cast<size_t>(n));
    env->GetFloatArrayRegion(hz, 0, n, f.data());
    const auto db = sonica::EqMath::responseDb(s, f, sampleRate, eq, correction);
    env->SetFloatArrayRegion(out, 0, n, db.data());
    return n;
}

// ---------------------------------------------------------------------------------------------- the sound chain

/** A new sound chain (one per player: the main one and the crossfade's tail). 0 if out of memory. */
SONICA_JNI(jlong, chainNew)(JNIEnv*, jclass) {
    auto* c = new (std::nothrow) JniChain();
    return static_cast<jlong>(reinterpret_cast<intptr_t>(c));
}

SONICA_JNI(void, chainFree)(JNIEnv*, jclass, jlong h) { delete chainOf(h); }

/** New settings (a packed array, S_SIZE floats) at this sample rate. Returns 0, ERR_HANDLE or ERR_BUFFER. */
SONICA_JNI(jint, chainConfigure)(JNIEnv* env, jclass, jlong h, jfloatArray settings, jdouble sampleRate) {
    JniChain* c = chainOf(h);
    if (!c) return ERR_HANDLE;
    float p[S::SIZE];
    if (!readSettings(env, settings, p)) return ERR_BUFFER;
    unpack(p, c->settings);
    c->chain.configure(c->settings, sampleRate);
    return 0;
}

/** Forgets the filters' memory (after a seek, or a song that doesn't follow on). */
SONICA_JNI(void, chainFlush)(JNIEnv*, jclass, jlong h) {
    if (JniChain* c = chainOf(h)) c->chain.flush();
}

/** Automix transition effects (any thread): bass cut 0..1, high-pass Hz (0 off), echo send 0..1, echo time ms,
 *  dry 0..1. Taken by the next process call. */
SONICA_JNI(void, chainSetFx)(JNIEnv*, jclass, jlong h, jfloat lowCut, jfloat highpassHz, jfloat echoSend, jfloat echoMs,
                             jfloat dry) {
    if (JniChain* c = chainOf(h)) {
        const float v[5] = {lowCut, highpassHz, echoSend, echoMs, dry};
        c->setFx(v);
    }
}

/** Nothing to do for this many channels: samples can go through untouched (bit-perfect). */
SONICA_JNI(jboolean, chainIsTransparent)(JNIEnv*, jclass, jlong h, jint channels) {
    JniChain* c = chainOf(h);
    if (!c) return JNI_TRUE;
    c->takeFx();
    return c->chain.isTransparent(channels) ? JNI_TRUE : JNI_FALSE;
}

/** True when the last process call changed the sound. */
SONICA_JNI(jboolean, chainAltered)(JNIEnv*, jclass, jlong h) {
    JniChain* c = chainOf(h);
    return c && c->chain.altered() ? JNI_TRUE : JNI_FALSE;
}

/**
 * The phone's sound path: frames frames of channels-channel interleaved 16-bit samples (native byte order, as
 * Media3 hands them over) from in at byte inPos to out at byte outPos, both direct ByteBuffers. Exactly
 * EqProcessor.queueInput: when the chain has nothing to do (and no visualizer and no karaoke stems) the bytes are
 * copied untouched; otherwise samples / 32768 go through the chain and come back through Dither.to16, dithered only
 * if the chain changed them. viz, when given (at least frames long), gets the output's mid for every frame.
 * Returns the output's channel count (2 for 4-channel stems, else channels), or an ERR_* code.
 */
SONICA_JNI(jint, chainProcessPcm16)(JNIEnv* env, jclass, jlong h, jobject in, jint inPos, jobject out, jint outPos,
                                    jint channels, jint frames, jfloatArray viz) {
    JniChain* c = chainOf(h);
    int outCh = 0;
    if (const jint e = checkArgs(env, c, inPos, outPos, channels, frames, viz, outCh)) return e;
    const size_t n = static_cast<size_t>(frames) * static_cast<size_t>(channels);
    auto* src = directAt(env, in, inPos, static_cast<int64_t>(n) * 2);
    auto* dst = directAt(env, out, outPos, static_cast<int64_t>(frames) * outCh * 2);
    if (!src || !dst) return ERR_BUFFER;
    if ((reinterpret_cast<uintptr_t>(src) | reinterpret_cast<uintptr_t>(dst)) & 1u) return ERR_ALIGN;
    c->takeFx();
    if (frames == 0) return outCh;
    const bool stems = channels == 4;
    if (!stems && !viz && c->chain.isTransparent(channels)) {
        if (src != dst) std::memmove(dst, src, n * 2);
        return outCh;
    }
    // All of the input is read before any output is written, so in and out may even be the same memory.
    float* w = JniChain::room(c->work, n);
    const auto* s16 = reinterpret_cast<const int16_t*>(src);
    for (size_t i = 0; i < n; i++) w[i] = static_cast<float>(s16[i]) / 32768.0f;
    float* o = stems ? JniChain::room(c->work2, static_cast<size_t>(frames) * 2) : w;
    const int ch = c->chain.process(w, channels, frames, o);
    const bool dither = c->chain.altered();
    auto* d16 = reinterpret_cast<int16_t*>(dst);
    const size_t m = static_cast<size_t>(frames) * static_cast<size_t>(ch);
    for (size_t i = 0; i < m; i++) d16[i] = c->dither.to16(o[i], dither);
    writeViz(env, viz, o, ch, frames);
    return ch;
}

/**
 * Float samples (native byte order) in direct ByteBuffers: frames frames from in at byte inPos to out at byte
 * outPos. in and out may be the same buffer at the same position unless the input is 4-channel stems. No
 * conversion, no dither. Returns the output's channel count, or an ERR_* code.
 */
SONICA_JNI(jint, chainProcessFloat)(JNIEnv* env, jclass, jlong h, jobject in, jint inPos, jobject out, jint outPos,
                                    jint channels, jint frames, jfloatArray viz) {
    JniChain* c = chainOf(h);
    int outCh = 0;
    if (const jint e = checkArgs(env, c, inPos, outPos, channels, frames, viz, outCh)) return e;
    const size_t n = static_cast<size_t>(frames) * static_cast<size_t>(channels);
    const size_t outN = static_cast<size_t>(frames) * static_cast<size_t>(outCh);
    auto* src = directAt(env, in, inPos, static_cast<int64_t>(n) * 4);
    auto* dst = directAt(env, out, outPos, static_cast<int64_t>(outN) * 4);
    if (!src || !dst) return ERR_BUFFER;
    if ((reinterpret_cast<uintptr_t>(src) | reinterpret_cast<uintptr_t>(dst)) & 3u) return ERR_ALIGN;
    c->takeFx();
    if (frames == 0) return outCh;
    const float* fin = reinterpret_cast<const float*>(src);
    auto* fout = reinterpret_cast<float*>(dst);
    if (mustCopy(src, n * 4, dst, outN * 4, outCh == channels)) {
        float* w = JniChain::room(c->work, n);
        std::memcpy(w, fin, n * 4);
        fin = w;
    }
    const int ch = c->chain.process(fin, channels, frames, fout);
    writeViz(env, viz, fout, ch, frames);
    return ch;
}

/** The same for FloatArrays (offsets in floats): for code that works on arrays, like the DJ Deck. */
SONICA_JNI(jint, chainProcessFloatArray)(JNIEnv* env, jclass, jlong h, jfloatArray in, jint inOff, jfloatArray out,
                                         jint outOff, jint channels, jint frames, jfloatArray viz) {
    JniChain* c = chainOf(h);
    int outCh = 0;
    if (const jint e = checkArgs(env, c, inOff, outOff, channels, frames, viz, outCh)) return e;
    if (!in || !out) return ERR_BUFFER;
    const int64_t n = static_cast<int64_t>(frames) * channels;
    const int64_t outN = static_cast<int64_t>(frames) * outCh;
    if (inOff + n > env->GetArrayLength(in) || outOff + outN > env->GetArrayLength(out)) return ERR_BUFFER;
    c->takeFx();
    if (frames == 0) return outCh;
    // No JNI calls between getting and releasing the arrays (the garbage collector may be held off meanwhile).
    const bool same = env->IsSameObject(in, out);
    auto* a = static_cast<float*>(env->GetPrimitiveArrayCritical(in, nullptr));
    if (!a) return ERR_BUFFER;
    auto* b = same ? a : static_cast<float*>(env->GetPrimitiveArrayCritical(out, nullptr));
    if (!b) {
        env->ReleasePrimitiveArrayCritical(in, a, JNI_ABORT);
        return ERR_BUFFER;
    }
    const float* fin = a + inOff;
    float* fout = b + outOff;
    if (mustCopy(fin, static_cast<size_t>(n) * 4, fout, static_cast<size_t>(outN) * 4, outCh == channels)) {
        float* w = JniChain::room(c->work, static_cast<size_t>(n));
        std::memcpy(w, fin, static_cast<size_t>(n) * 4);
        fin = w;
    }
    const int ch = c->chain.process(fin, channels, frames, fout);
    float* v = viz ? static_cast<float*>(env->GetPrimitiveArrayCritical(viz, nullptr)) : nullptr;
    if (v) {
        vizFrom(fout, ch, frames, v);
        env->ReleasePrimitiveArrayCritical(viz, v, 0);
    }
    if (!same) env->ReleasePrimitiveArrayCritical(out, b, 0);
    env->ReleasePrimitiveArrayCritical(in, a, same ? 0 : JNI_ABORT);
    return ch;
}

// ---------------------------------------------------------------------------------------------- decoding

/**
 * What the engine's FFmpeg decoder makes of a song (a file path, or "pipe:<fd>" for an open file descriptor; this
 * build of FFmpeg has no network). Blocks while it reads the file's start: not on the main thread.
 * Returns "label\trate\tchannels\tdurationMs\tcodec\tbits\tkbps\tlossless" ("FLAC 24-bit 96 kHz\t96000\t2\t..."),
 * or "!" and why it can't be played.
 */
SONICA_JNI(jstring, probe)(JNIEnv* env, jclass, jstring url) {
#ifdef SONICA_HAS_FFMPEG
    std::string error;
    const auto d = sonica::Decoder::open(toUtf8(env, url), sonica::Decoder::Options{}, &error);
    if (!d) return toJava(env, "!" + (error.empty() ? std::string("Can't open") : error));
    const auto& f = d->format();
    std::string s = f.label();
    s += '\t' + std::to_string(d->rate()) + '\t' + std::to_string(d->channels()) + '\t' +
         std::to_string(d->durationMs()) + '\t' + f.codec + '\t' + std::to_string(f.bits) + '\t' +
         std::to_string(f.kbps) + '\t' + (f.lossless ? "1" : "0");
    return toJava(env, s);
#else
    (void)url;
    return toJava(env, "!This build has no decoder");
#endif
}

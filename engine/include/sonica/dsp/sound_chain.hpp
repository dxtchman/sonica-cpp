// AutoEQ headphone correction (up to 16 filters), then the EQ bands plus bass/treble shelves, the clipping guard,
// volume leveling, karaoke stems, mono, balance, stereo width, crossfeed, the Automix transition effects and a
// real limiter. Works on interleaved float samples (any rate, 1-8 channels; 4 channels are karaoke stems, mixed
// down to stereo). Single-threaded: one chain per playing song.
//
// Translated from shared/common/com/andy/sonica/Dsp.kt (class SoundChain). The arithmetic is the same, in the
// same order and precision, so the output matches the Kotlin chain sample for sample (tests/dsp_golden_test.cpp).
#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "sonica/dsp/biquad.hpp"
#include "sonica/dsp/eq_math.hpp"
#include "sonica/dsp/sound_settings.hpp"

namespace sonica {

class SoundChain {
public:
    /** -0.3 dBFS: the limiter keeps everything under this. */
    static constexpr double LIMIT = 0.966;

    // ---------- Automix transition effects (the player sets these during a blend) ----------
    /** 0 = full bass, 1 = bass gone (bass swap). */
    float fxLowCut = 0;
    /** A high-pass sweeping up through the song (filter sweep); 0 = off. */
    float fxHighpassHz = 0;
    /** How much of the song feeds the echo (echo out), and the echo's time. */
    float fxEchoSend = 0;
    float fxEchoMs = 250;
    /** The song itself (1) or only its echo (0). */
    float fxDry = 1;
    void resetFx() { fxLowCut = 0; fxHighpassHz = 0; fxEchoSend = 0; fxDry = 1; }

    void configure(const SoundSettings& s, double sampleRate);
    /** Makes the echo's memory (1.5 MB) now, off the audio thread, before an Automix "echo out" is used. Without
     *  it, the first block with an echo makes it inside process(). */
    void prepareFx();
    /** Forgets the filters' memory (after a seek, or a new song that doesn't follow on). */
    void flush();
    /** Nothing to do for this many channels: the samples can go through untouched. */
    bool isTransparent(int channels) const;
    /**
     * Processes frames frames of inCh-channel interleaved input into out (which may be the same buffer when the
     * channel count doesn't change). Returns the output's channel count: 2 for 4-channel stems, else inCh.
     */
    int process(const float* input, int inCh, int frames, float* out);
    /** True when the last process call changed the sound (so going back to integers needs dither). */
    bool altered() const { return altered_; }

private:
    static constexpr int kAuto = AutoEqFormat::MAX_FILTERS;
    static constexpr int kCount = EqMath::FILTERS;
    static constexpr int kEchoLen = 192000;

    bool fxOn() const;
    /** After each block: a NaN/Inf sample would otherwise poison the filters for the rest of the song, and
     *  states left decaying in silence sink into the CPU-costly denormal range. Neither changes valid output. */
    void tidyState();

    std::array<BiquadCoef, kCount> coef_{};
    std::array<bool, kCount> active_{};
    /** The active filters' indices, in chain order (the Kotlin loop skips inactive ones the same way). */
    std::vector<int> activeList_;
    std::array<std::array<double, kCount * 2>, 8> state_{};
    bool filtering_ = false;
    double gain_ = 1.0;
    bool monoOn_ = false;
    double balL_ = 1.0;
    double balR_ = 1.0;
    double x_[8] = {};
    bool configured_ = false;

    // Stereo width (mid/side) and crossfeed (each side's lows blended into the other through a 700 Hz low-pass).
    double widthNow_ = 1.0;
    bool crossfeedOn_ = false;
    double cfA_ = 0.9;
    double cfL_ = 0.0;
    double cfR_ = 0.0;
    // A real limiter instead of squashing each sample: one gain for all channels that dips instantly for a peak
    // and comes back over ~60 ms, so nothing goes over -0.3 dBFS and the stereo picture doesn't shift.
    double limEnv_ = 0.0;
    double limRelease_ = 0.9999;
    double sr_ = 44100.0;

    // Karaoke stems (instrumental L/R, vocals L/R): the vocals glide to the Sing slider's level.
    double vocalTarget_ = 1.0;
    double vocalNow_ = 1.0;

    BiquadCoef fxShelfK_{};
    BiquadCoef fxHpK_{};
    std::array<std::array<double, 4>, 2> fxS_{};
    /** The echo's memory, made the first time an echo is used (1.5 MB that most songs never need). */
    std::vector<float> echo_[2];
    int echoPos_ = 0;
    int echoTail_ = 0;
    /** The echo's memory holds something (so a flush has to clear it). */
    bool echoDirty_ = false;

    bool altered_ = false;
};

} // namespace sonica

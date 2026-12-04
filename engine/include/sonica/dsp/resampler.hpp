// Studio-quality sample-rate conversion: a polyphase windowed-sinc filter (Kaiser window, beta 11, 64 zero
// crossings a side, 512 phases interpolated), flat to about 0.9 of the lower Nyquist (19.8 kHz at 44.1 kHz) and
// over 110 dB down past it, the class of converter SoX's "very high quality" mode is. Streaming: push input,
// pull output. The rates can change on the fly (pitch), within one song. Interleaved float samples, any number
// of channels.
//
// Translated from shared/common/com/andy/sonica/Resample.kt (class Resampler); the multiply-adds run in float in
// the same order as the Kotlin, so the output is the same.
#pragma once

#include <vector>

namespace sonica {

class Resampler {
public:
    explicit Resampler(int channels) : channels_(channels) {}

    int channels() const { return channels_; }
    /** True when the rates are equal: samples can skip this altogether. */
    bool passthrough() const;
    void setRates(double input, double output);
    /** Starts over (a new song that doesn't follow on, or a seek). */
    void reset();
    /** Adds n frames from src starting at frame from. */
    void push(const float* src, int n, int from = 0);
    /** The end of the stream: lets the last samples out. */
    void drain();
    /** Output frames that are ready right now. */
    int available() const;
    /** Writes up to max frames to dst at frame at; returns how many. */
    int pull(float* dst, int max, int at = 0);

private:
    static constexpr int PHASES = 512;
    static constexpr double ZERO_CROSSINGS = 64.0;
    static constexpr double BETA = 11.0;
    static double bessel0(double x);

    void build(double c);
    void ensure(int n);
    void prime();

    int channels_;
    double inRate_ = 48000.0;
    double outRate_ = 48000.0;
    /** Input frames per output frame. */
    double step_ = 1.0;
    double cutoff_ = 0.0;
    int half_ = 0;
    int width_ = 0;
    std::vector<float> table_;
    std::vector<float> buf_;
    int frames_ = 0;
    double pos_ = 0.0;
    bool primed_ = false;
};

} // namespace sonica

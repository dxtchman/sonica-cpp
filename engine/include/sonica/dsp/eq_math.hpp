// The equalizer's layouts, presets and curve: what every app's EQ screen and player share.
// Translated from shared/common/com/andy/sonica/Dsp.kt (object EqMath).
#pragma once

#include <string>
#include <vector>

#include "sonica/autoeq.hpp"
#include "sonica/dsp/biquad.hpp"
#include "sonica/dsp/sound_settings.hpp"

namespace sonica::EqMath {

inline constexpr float DEFAULT_Q = 1.1f;
/** The most bands there can be. */
inline constexpr int MAX_BANDS = 32;
/** Every filter the chain can run: headphone correction, the bands, then the bass and treble shelves. */
inline constexpr int FILTERS = AutoEqFormat::MAX_FILTERS + MAX_BANDS + 2;

const std::vector<float>& defaultFreqs();
/** The layouts: 10 bands an octave apart, 15 two-thirds of an octave apart, 31 a third (the ISO standard). */
const std::vector<int>& bandCounts();
/** The old 32-band layout, only to carry saved settings over to 31. */
const std::vector<float>& old32();
std::vector<float> iso31Freqs();

/** The standard frequencies for a 10-, 15- or 31-band EQ. */
std::vector<float> defaultFreqsFor(int n);
/** Each band's standard width: Q 1.1 an octave apart, 2.15 two-thirds apart, 4.32 a third apart. */
float defaultQ(int n);

/** "1.5" with one decimal, the same on every platform and language. */
std::string oneDecimal(float v);
std::string freqLabel(float f);

/** A curve made for one set of frequencies, read off at another (straight lines between bands, on a log scale). */
std::vector<float> resample(const std::vector<float>& values, const std::vector<float>& from, const std::vector<float>& to);
/** A preset (always written for the 10 standard bands) for however many bands are in use. */
std::vector<float> presetFor(const std::vector<float>& values, int n);
/** "1.0,2.5,…": 10, 15 or 31 values (anything else reads as 10; the old 32-band layout becomes 31). */
std::vector<float> parseBands(const std::string& s);

struct Preset {
    std::string name;
    std::string group;
    std::vector<float> values;
};
/** The built-in presets, written for the 10 standard bands (31 Hz … 16 kHz) and stretched when there are more. */
const std::vector<Preset>& builtIn();
const Preset* findPreset(const std::string& name);

/** Every filter in order (headphone correction, the bands, bass shelf, treble shelf) into coef/active. */
void design(double sr, BiquadCoef* coef, bool* active, bool on, const AutoEqProfile* ap,
            const std::vector<float>& bands, const std::vector<float>& freqs, const std::vector<float>& qs,
            float bass, float treble);

/** The loudest point of the whole curve, in dB (positive = some frequency is boosted). */
double peakDb(const BiquadCoef* coef, const bool* active, int count, double sr);

/** The curve in dB at each of hz, for drawing it. */
std::vector<float> responseDb(const SoundSettings& s, const std::vector<float>& hz, double sr = 48000.0,
                              bool eq = true, bool correction = true);

/** How far "Prevent clipping" turns things down right now (0 or negative dB). */
float guardDb(const SoundSettings& s, double sr = 48000.0);

} // namespace sonica::EqMath

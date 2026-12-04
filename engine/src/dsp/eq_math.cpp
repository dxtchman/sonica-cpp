// Translated from shared/common/com/andy/sonica/Dsp.kt (object EqMath).
#include "sonica/dsp/eq_math.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <limits>

#include "sonica/kt.hpp"
#include "sonica/parse.hpp"

namespace sonica::EqMath {

namespace {

const std::vector<float> kIso31 = {20.f, 25.f, 31.5f, 40.f, 50.f, 63.f, 80.f, 100.f, 125.f, 160.f, 200.f, 250.f,
                                   315.f, 400.f, 500.f, 630.f, 800.f, 1000.f, 1250.f, 1600.f, 2000.f, 2500.f, 3150.f,
                                   4000.f, 5000.f, 6300.f, 8000.f, 10000.f, 12500.f, 16000.f, 20000.f};
const std::vector<float> kIso15 = {25.f, 40.f, 63.f, 100.f, 160.f, 250.f, 400.f, 630.f, 1000.f, 1600.f,
                                   2500.f, 4000.f, 6300.f, 10000.f, 16000.f};

float nice(double f) {
    if (f < 100) return static_cast<float>(kt::roundToInt(f));
    if (f < 1000) return static_cast<float>(kt::roundToInt(f / 5) * 5);
    if (f < 10000) return static_cast<float>(kt::roundToInt(f / 50) * 50);
    return static_cast<float>(kt::roundToInt(f / 500) * 500);
}

std::vector<float> makeOld32() {
    std::vector<float> v(32);
    for (int i = 0; i < 32; i++) v[i] = nice(20.0 * std::pow(1000.0, i / 31.0));
    return v;
}

// Kotlin's String.toFloatOrNull on an already trimmed string: Java float syntax, including a trailing f/F/d/D.
bool parseFloat(std::string s, float& out) {
    if (s.empty()) return false;
    char last = s.back();
    if (last == 'f' || last == 'F' || last == 'd' || last == 'D') {
        s.pop_back();
        if (s.empty()) return false;
    }
    if (std::isspace(static_cast<unsigned char>(s.front())) || std::isspace(static_cast<unsigned char>(s.back())))
        return false;
    // Hex floats and words other than NaN/Infinity aren't Java float syntax; strtof accepts more, so screen them.
    for (char c : s) {
        if (!(std::isdigit(static_cast<unsigned char>(c)) || c == '.' || c == '-' || c == '+' || c == 'e' || c == 'E')) {
            if (s == "NaN" || s == "Infinity" || s == "+Infinity" || s == "-Infinity") break;
            return false;
        }
    }
    char* end = nullptr;
    const float v = strtofC(s.c_str(), &end);
    if (end != s.c_str() + s.size()) return false;
    out = v;
    return true;
}

std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    // Kotlin's trim() drops every char <= ' ' that is whitespace; for these strings that's the same as isspace.
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) a++;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) b--;
    return s.substr(a, b - a);
}

Preset p(const char* name, const char* group, std::initializer_list<float> v) { return Preset{name, group, v}; }

bool validFilter(double fc, double q, double gain) {
    return fc > 0 && q > 0 && std::isfinite(fc) && std::isfinite(q) && std::isfinite(gain);
}

} // namespace

const std::vector<float>& defaultFreqs() {
    static const std::vector<float> v = {31.f, 62.f, 125.f, 250.f, 500.f, 1000.f, 2000.f, 4000.f, 8000.f, 16000.f};
    return v;
}

const std::vector<int>& bandCounts() {
    static const std::vector<int> v = {10, 15, 31};
    return v;
}

const std::vector<float>& old32() {
    static const std::vector<float> v = makeOld32();
    return v;
}

std::vector<float> iso31Freqs() { return kIso31; }

std::vector<float> defaultFreqsFor(int n) {
    switch (n) {
        case 31: return kIso31;
        case 15: return kIso15;
        case 32: return old32();
        default: return defaultFreqs();
    }
}

float defaultQ(int n) {
    switch (n) {
        case 31:
        case 32: return 4.32f;
        case 15: return 2.15f;
        default: return DEFAULT_Q;
    }
}

std::string oneDecimal(float v) {
    const int32_t r = kt::roundToInt(v * 10.0f);
    const char* sign = r < 0 ? "-" : "";
    const int64_t a = std::llabs(static_cast<int64_t>(r));
    return std::string(sign) + std::to_string(a / 10) + "." + std::to_string(a % 10);
}

std::string freqLabel(float f) {
    if (f >= 10000.0f) return std::to_string(kt::roundToInt(f / 1000.0f)) + "k";
    if (f >= 1000.0f) {
        if (kt::roundToInt(f / 100.0f) % 10 == 0) return std::to_string(kt::roundToInt(f / 1000.0f)) + "k";
        std::string s = oneDecimal(f / 1000.0f);
        if (s.size() >= 2 && s.compare(s.size() - 2, 2, ".0") == 0) s.resize(s.size() - 2);
        return s + "k";
    }
    if (f < 100.0f && std::fabs(f - static_cast<float>(kt::roundToInt(f))) > 0.05f) return oneDecimal(f);
    return std::to_string(kt::roundToInt(f));
}

std::vector<float> resample(const std::vector<float>& values, const std::vector<float>& from, const std::vector<float>& to) {
    std::vector<float> out(to.size());
    // Kotlin throws for these (index out of bounds); the C++ returns zeros rather than read past the end.
    if (!values.empty() && (from.empty() || values.size() < from.size())) return out;
    for (size_t i = 0; i < to.size(); i++) {
        const float f = to[i];
        if (values.empty()) {
            out[i] = 0.0f;
        } else if (f <= from.front()) {
            out[i] = values.front();
        } else if (f >= from.back()) {
            out[i] = values.back();
        } else {
            size_t j = 0;
            bool found = false;
            for (size_t m = 0; m < from.size(); m++) {
                if (from[m] >= f) { j = m; found = true; break; }
            }
            // indexOfFirst gives -1 when nothing matches; coerceAtLeast(1) then makes it 1.
            if (!found || j < 1) j = 1;
            const float t = kt::coerceIn(kt::lnf(f / from[j - 1]) / kt::lnf(from[j] / from[j - 1]), 0.0f, 1.0f);
            out[i] = values[j - 1] + (values[j] - values[j - 1]) * t;
        }
    }
    return out;
}

std::vector<float> presetFor(const std::vector<float>& values, int n) {
    if (static_cast<int>(values.size()) == n) return values;
    return resample(values, defaultFreqsFor(static_cast<int>(values.size())), defaultFreqsFor(n));
}

std::vector<float> parseBands(const std::string& s) {
    std::vector<float> parts;
    size_t start = 0;
    while (true) {
        const size_t comma = s.find(',', start);
        const std::string piece = s.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
        float v;
        if (parseFloat(trim(piece), v)) parts.push_back(v);
        if (comma == std::string::npos) break;
        start = comma + 1;
    }
    if (parts.size() == 15 || parts.size() == 31) return parts;
    if (parts.size() == 32) return resample(parts, old32(), kIso31);
    std::vector<float> out(10, 0.0f);
    for (size_t i = 0; i < 10 && i < parts.size(); i++) out[i] = parts[i];
    return out;
}

const std::vector<Preset>& builtIn() {
    static const std::vector<Preset> v = {
        p("Flat", "Fix", {0, 0, 0, 0, 0, 0, 0, 0, 0, 0}),
        p("Pop", "Genre", {-1.5f, -1, 0, 2, 4, 4, 2, 0, -1, -1.5f}),
        p("Rock", "Genre", {5, 4, 3, 1.5f, -0.5f, -1, 0.5f, 2.5f, 3.5f, 4.5f}),
        p("Metal", "Genre", {4, 4, 2, -1, -2.5f, -1, 2, 3.5f, 3.5f, 2.5f}),
        p("Hip-hop", "Genre", {5, 4.5f, 1.5f, 3, -1, -1, 1.5f, -0.5f, 2, 3}),
        p("Trap", "Genre", {7, 6, 2.5f, 0, -1.5f, -0.5f, 0.5f, 1, 3, 3.5f}),
        p("R&B", "Genre", {2.5f, 6.5f, 5.5f, 1.5f, -2, -1.5f, 2.5f, 2.5f, 3, 3.5f}),
        p("EDM", "Genre", {6, 5, 2, 0, -2, 0, 1, 2, 4, 5}),
        p("House", "Genre", {4, 5.5f, 3.5f, 0, -1, 0, 1, 1.5f, 2.5f, 2.5f}),
        p("Trance", "Genre", {4, 4, 1.5f, 0, -1, 0, 1, 2.5f, 3.5f, 4.5f}),
        p("Drum & bass", "Genre", {6, 5.5f, 2, -1, -1.5f, 0, 2, 2.5f, 3, 3}),
        p("Dubstep", "Genre", {7, 6, 3, 0, -2, -1, 1, 2, 3, 3}),
        p("Electronic", "Genre", {4.5f, 4, 1, 0, -2, 2, 1, 1.5f, 4, 5}),
        p("Dance", "Genre", {3.5f, 6.5f, 5, 0, 2, 3.5f, 5, 4.5f, 3.5f, 0}),
        p("Latin", "Genre", {4.5f, 3, 0, 0, -1.5f, -1.5f, -1.5f, 0, 3, 4.5f}),
        p("Reggae", "Genre", {5, 4, 2, 0, -2, -1, 0, 1, 2, 2}),
        p("K-pop", "Genre", {2, 2, 1, 0, 0, 1, 2, 3, 3, 3}),
        p("Country", "Genre", {2, 2, 1, 0, -1, 1, 3, 3.5f, 2.5f, 2}),
        p("Jazz", "Genre", {4, 3, 1.5f, 2.5f, -1.5f, -1.5f, 0, 1.5f, 3, 4}),
        p("Classical", "Genre", {4.5f, 3.5f, 3, 2.5f, -1.5f, -1.5f, 0, 2, 3, 3.5f}),
        p("Acoustic", "Genre", {5, 5, 4, 1, 2, 2, 3.5f, 4, 3.5f, 2}),
        p("Piano", "Genre", {3, 2, 0, 2.5f, 3, 1.5f, 3.5f, 4.5f, 3, 3.5f}),
        p("Lounge", "Genre", {-3, -1.5f, -0.5f, 1.5f, 4, 2.5f, 0, -1.5f, 2, 1}),
        p("Lo-fi", "Genre", {3, 3, 2, 1, 0, 0, -1, -2, -3, -4}),
        p("Bass boost", "Sound", {5.5f, 4.5f, 3.5f, 2.5f, 1.25f, 0, 0, 0, 0, 0}),
        p("Deep bass", "Sound", {8, 6, 2, 0, 0, 0, 0, 0, 0, 0}),
        p("Bass + treble", "Sound", {5, 4, 2, 0, -1, -1, 0, 2, 4, 5}),
        p("Treble boost", "Sound", {0, 0, 0, 0, 0, 1.25f, 2.5f, 3.5f, 4.25f, 5.5f}),
        p("Vocal", "Sound", {-1.5f, -3, -3, 1.5f, 3.75f, 3.75f, 3, 1.5f, 0, -1.5f}),
        p("Warm", "Sound", {3, 3, 2, 1, 0, 0, -1, -1.5f, -2, -2.5f}),
        p("Bright", "Sound", {-1, -1, 0, 0, 0, 1, 2, 3, 4, 4}),
        p("Loudness", "Sound", {5.5f, 4.25f, 0, 0, -2, 0, -1, -5, 5, 1}),
        p("Bass reducer", "Fix", {-5.5f, -4.25f, -3.5f, -2.5f, -1.25f, 0, 0, 0, 0, 0}),
        p("Treble reducer", "Fix", {0, 0, 0, 0, 0, -1.25f, -2.5f, -3.5f, -4.25f, -5.5f}),
        p("Small speakers", "Fix", {5.5f, 4.25f, 3.5f, 2.5f, 1.25f, 0, -1.25f, -2.5f, -3.5f, -4.25f}),
        p("Car", "Fix", {4, 3, 1, -1, -1, 0, 1, 2, 2, 1}),
        p("Late night", "Fix", {-3, -2, -1, 0, 1, 2, 2, 1, -1, -2}),
        p("Spoken word", "Fix", {-3.5f, -0.5f, 0, 0.7f, 3.5f, 4.6f, 4.8f, 4.3f, 2.5f, 0}),
    };
    return v;
}

const Preset* findPreset(const std::string& name) {
    for (const auto& pr : builtIn())
        if (pr.name == name) return &pr;
    return nullptr;
}

void design(double sr, BiquadCoef* coef, bool* active, bool on, const AutoEqProfile* ap,
            const std::vector<float>& bands, const std::vector<float>& freqs, const std::vector<float>& qs,
            float bass, float treble) {
    const int autoN = AutoEqFormat::MAX_FILTERS;
    for (int i = 0; i < autoN; i++) {
        const AutoEqFilter* f = (ap && i < static_cast<int>(ap->filters.size())) ? &ap->filters[i] : nullptr;
        // Sonica's own rule, not the Kotlin's: a filter with Q or frequency <= 0 or a NaN would make every sample
        // NaN, so it is left out (valid settings come out exactly as in the Kotlin).
        active[i] = f != nullptr && std::fabs(f->gain) > 0.05 && f->fc < sr * 0.45 && validFilter(f->fc, f->q, f->gain);
        if (f != nullptr && active[i]) {
            if (f->type == "LSC")
                Biquad::shelf(coef[i], f->fc, f->gain, sr, false, f->q);
            else if (f->type == "HSC")
                Biquad::shelf(coef[i], f->fc, f->gain, sr, true, f->q);
            else
                Biquad::peaking(coef[i], f->fc, f->q, f->gain, sr);
        }
    }
    const int n = static_cast<int>(std::min({bands.size(), freqs.size(), qs.size(), static_cast<size_t>(MAX_BANDS)}));
    for (int i = 0; i < MAX_BANDS; i++) {
        const double g = (on && i < n) ? static_cast<double>(bands[i]) : 0.0;
        active[autoN + i] = std::fabs(g) > 0.05 && i < n && freqs[i] < sr * 0.45 && validFilter(freqs[i], qs[i], g);
        if (active[autoN + i]) Biquad::peaking(coef[autoN + i], freqs[i], qs[i], g, sr);
    }
    const int shelves = autoN + MAX_BANDS;
    const double bs = on ? static_cast<double>(bass) : 0.0;
    active[shelves] = std::fabs(bs) > 0.05 && std::isfinite(bs);
    if (active[shelves]) Biquad::shelf(coef[shelves], 105.0, bs, sr, false);
    const double tr = on ? static_cast<double>(treble) : 0.0;
    active[shelves + 1] = std::fabs(tr) > 0.05 && 7500.0 < sr * 0.45 && std::isfinite(tr);
    if (active[shelves + 1]) Biquad::shelf(coef[shelves + 1], 7500.0, tr, sr, true);
}

double peakDb(const BiquadCoef* coef, const bool* active, int count, double sr) {
    double peak = -std::numeric_limits<double>::infinity();
    const double top = std::min(20000.0, sr * 0.45);
    const int n = 160;
    for (int p = 0; p < n; p++) {
        const double f = 20.0 * std::pow(top / 20.0, p / (n - 1.0));
        double db = 0.0;
        for (int i = 0; i < count; i++)
            if (active[i]) db += Biquad::magDb(coef[i], f, sr);
        peak = std::max(peak, db);
    }
    return std::isfinite(peak) ? peak : 0.0;
}

std::vector<float> responseDb(const SoundSettings& s, const std::vector<float>& hz, double sr, bool eq, bool correction) {
    BiquadCoef coef[FILTERS] = {};
    bool act[FILTERS] = {};
    const AutoEqProfile* ap = (correction && s.correction) ? &*s.correction : nullptr;
    design(sr, coef, act, s.eqOn && eq, ap, s.bands, s.freqs, s.qs, s.bass, s.treble);
    std::vector<float> out(hz.size());
    for (size_t p = 0; p < hz.size(); p++) {
        double db = 0.0;
        for (int i = 0; i < FILTERS; i++)
            if (act[i]) db += Biquad::magDb(coef[i], hz[p], sr);
        out[p] = static_cast<float>(db);
    }
    return out;
}

float guardDb(const SoundSettings& s, double sr) {
    if (!s.autoHeadroom) return 0.0f;
    BiquadCoef coef[FILTERS] = {};
    bool act[FILTERS] = {};
    design(sr, coef, act, s.eqOn, s.correction ? &*s.correction : nullptr, s.bands, s.freqs, s.qs, s.bass, s.treble);
    const double pre = s.eqOn ? static_cast<double>(s.preamp) : 0.0;
    return static_cast<float>(-std::max(0.0, peakDb(coef, act, FILTERS, sr) + pre));
}

} // namespace sonica::EqMath

// The sound chain never stays broken: a NaN/Inf sample costs one block, impossible EQ values are ignored, and
// none of this changes what valid settings and samples produce (dsp_golden_test proves that part).
#include <cmath>
#include <cstdio>
#include <limits>
#include <string>
#include <vector>

#include "sonica/dsp/eq_math.hpp"
#include "sonica/dsp/sound_chain.hpp"

using namespace sonica;

namespace {

int gFailures = 0;
void check(bool ok, const std::string& what) {
    std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok) gFailures++;
}

constexpr int B = 512;

std::vector<float> signal(int blocks) {
    std::vector<float> s(static_cast<size_t>(blocks) * B * 2);
    for (size_t i = 0; i < s.size() / 2; i++) {
        s[i * 2] = static_cast<float>(0.4 * std::sin(i * 0.031) + 0.2 * std::sin(i * 0.47));
        s[i * 2 + 1] = static_cast<float>(0.4 * std::sin(i * 0.029) + 0.2 * std::sin(i * 0.53));
    }
    return s;
}

std::vector<float> run(SoundChain& c, const std::vector<float>& in, int fromBlock = 0) {
    std::vector<float> out(in.size() - static_cast<size_t>(fromBlock) * B * 2);
    for (size_t f = fromBlock * B, o = 0; f * 2 < in.size(); f += B, o += B)
        c.process(in.data() + f * 2, 2, B, out.data() + o * 2);
    return out;
}

bool allFinite(const float* p, size_t n) {
    for (size_t i = 0; i < n; i++)
        if (!std::isfinite(p[i])) return false;
    return true;
}

SoundSettings rock() {
    SoundSettings s;
    s.eqOn = true;
    s.bands = EqMath::findPreset("Rock")->values;
    s.replayGainDb = 3;
    s.width = 1.3f;
    s.crossfeed = true;
    return s;
}

} // namespace

int main() {
    const int blocks = 12, bad = 4;
    for (float poison : {std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN()}) {
        auto in = signal(blocks);
        in[(bad * B + 100) * 2] = poison;
        SoundChain a;
        a.configure(rock(), 44100);
        const auto outA = run(a, in);
        // After the broken block the chain starts clean: exactly like a fresh chain from the next block on.
        SoundChain b;
        b.configure(rock(), 44100);
        const auto outB = run(b, in, bad + 1);
        const size_t from = static_cast<size_t>(bad + 1) * B * 2;
        bool same = true;
        for (size_t i = 0; i < outB.size(); i++) same = same && outA[from + i] == outB[i];
        check(allFinite(outA.data() + from, outA.size() - from) && same,
              std::string("one ") + (std::isnan(poison) ? "NaN" : "Inf") + " sample costs one block, not the rest of the song");
    }
    {
        // A band with Q 0 (an imported EQ file, corrupt saved settings) is left out instead of making NaN.
        auto s = rock();
        s.qs[3] = 0.0f;
        SoundSettings ref = rock();
        ref.bands[3] = 0.0f;
        SoundChain a, b;
        a.configure(s, 44100);
        b.configure(ref, 44100);
        const auto in = signal(4);
        check(run(a, in) == run(b, in), "a band with Q 0 is ignored");
        AutoEqProfile p;
        p.filters = {{"PK", 1000.0f, 3.0f, 0.0f}, {"PK", 1000.0f, 3.0f, -1.0f}, {"PK", -50.0f, 3.0f, 1.0f},
                     {"PK", 1000.0f, std::numeric_limits<float>::quiet_NaN(), 1.0f}};
        SoundSettings c = rock();
        c.correction = p;
        SoundChain d;
        d.configure(c, 44100);
        SoundChain e;
        e.configure(rock(), 44100);
        check(run(d, in) == run(e, in), "headphone-correction filters with Q <= 0, frequency <= 0 or NaN gain are ignored");
    }
    {
        SoundSettings s = rock();
        s.preamp = std::numeric_limits<float>::quiet_NaN();
        s.replayGainDb = std::numeric_limits<float>::infinity();
        s.width = std::numeric_limits<float>::quiet_NaN();
        SoundChain a;
        a.configure(s, 44100);
        const auto in = signal(4);
        const auto out = run(a, in);
        check(allFinite(out.data(), out.size()), "NaN/Inf levels in the settings don't make NaN sound");
    }
    {
        // Long digital silence after music, then music again: silence stays exactly 0 and nothing breaks.
        SoundSettings s = rock();
        s.bands = EqMath::presetFor(EqMath::findPreset("Loudness")->values, 31);
        s.freqs = EqMath::defaultFreqsFor(31);
        s.qs = std::vector<float>(31, EqMath::defaultQ(31));
        SoundChain a;
        a.configure(s, 44100);
        auto in = signal(8);
        run(a, in);
        std::vector<float> zeros(static_cast<size_t>(B) * 2, 0.0f), out(zeros.size());
        bool silent = true;
        for (int i = 0; i < 44100 * 100 / B; i++) { // 100 s
            a.process(zeros.data(), 2, B, out.data());
            if (i > 44100 * 90 / B) for (float v : out) silent = silent && v == 0.0f; // the slowest filter has faded
        }
        check(silent, "long digital silence after music fades to exact silence");
    }
    std::printf("\n%d failed\n", gFailures);
    return gFailures == 0 ? 0 : 1;
}

// Runs the C++ sound code on the same signals and settings as the Kotlin reference (tests/reference/kotlin) and
// checks it gives the same numbers as the Kotlin did (tests/golden, written by the original Kotlin code).
//
// Usage: sonica_dsp_golden_test [golden dir]
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "sonica/dsp/dither.hpp"
#include "sonica/dsp/eq_math.hpp"
#include "sonica/dsp/resampler.hpp"
#include "sonica/dsp/sound_chain.hpp"

using namespace sonica;

namespace {

constexpr int FRAMES = 16384;
constexpr int BLOCK = 512;

std::string gDir;
int gFailures = 0;
int gChecks = 0;

void fail(const std::string& what) {
    gFailures++;
    std::printf("FAIL  %s\n", what.c_str());
}

std::vector<char> readFile(const std::string& name) {
    std::ifstream in(gDir + "/" + name, std::ios::binary);
    if (!in) {
        fail("can't read " + name);
        return {};
    }
    return std::vector<char>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

// The golden files are little-endian; so is every platform Sonica runs on.
std::vector<float> readF32(const std::string& name) {
    auto b = readFile(name);
    std::vector<float> v(b.size() / 4);
    std::memcpy(v.data(), b.data(), v.size() * 4);
    return v;
}

std::vector<int32_t> readI32(const std::string& name) {
    auto b = readFile(name);
    std::vector<int32_t> v(b.size() / 4);
    std::memcpy(v.data(), b.data(), v.size() * 4);
    return v;
}

/** Compares float sample arrays: how many are bit-identical, and the largest difference. */
void compareSamples(const std::string& what, const std::vector<float>& got, const std::vector<float>& want, double tol) {
    gChecks++;
    if (got.size() != want.size()) {
        fail(what + ": " + std::to_string(got.size()) + " samples, Kotlin made " + std::to_string(want.size()));
        return;
    }
    size_t same = 0;
    double maxDiff = 0;
    for (size_t i = 0; i < got.size(); i++) {
        if (std::memcmp(&got[i], &want[i], 4) == 0) {
            same++;
            continue;
        }
        const double d = std::fabs(static_cast<double>(got[i]) - want[i]);
        if (!(d <= maxDiff)) maxDiff = d; // NaN counts as the worst
    }
    const double pct = got.empty() ? 100.0 : 100.0 * same / got.size();
    char line[256];
    std::snprintf(line, sizeof line, "%-28s %6.2f%% bit-identical, largest difference %.3g", what.c_str(), pct, maxDiff);
    if (maxDiff > tol || std::isnan(maxDiff))
        fail(line);
    else
        std::printf("ok    %s\n", line);
}

// ---------------------------------------------------------------- the test cases file (same rules as GoldenGen.kt)

AutoEqProfile makeProfile() {
    AutoEqProfile p;
    p.name = "Demo";
    p.source = "test";
    p.preamp = -6.0f;
    p.filters = {
        {"LSC", 105.0f, 6.0f, 0.7f},  {"PK", 2000.0f, -3.0f, 1.41f}, {"PK", 6000.0f, -4.5f, 3.0f},
        {"HSC", 10000.0f, 2.0f, 0.7f}, {"PK", 30000.0f, 3.0f, 1.0f}, {"PK", 500.0f, 0.03f, 1.0f},
    };
    return p;
}

struct Case {
    std::map<std::string, std::string> kv;
    std::string s(const std::string& k, const std::string& d) const {
        auto it = kv.find(k);
        return it == kv.end() ? d : it->second;
    }
    float f(const std::string& k, float d) const {
        auto it = kv.find(k);
        return it == kv.end() ? d : std::strtof(it->second.c_str(), nullptr);
    }
    bool on(const std::string& k) const { return s(k, "") == "on"; }
    std::string name() const { return s("name", ""); }
    std::string input() const { return s("input", "stereo"); }
    float gain() const { return f("gain", 1.0f); }
    double rate() const { return std::strtod(s("rate", "44100").c_str(), nullptr); }
    std::string fx() const { return s("fx", ""); }
    int flushAt() const { return std::atoi(s("flushat", "-1").c_str()); }

    SoundSettings settings() const {
        std::string presetName = s("preset", "Flat");
        for (auto& c : presetName)
            if (c == '_') c = ' ';
        const EqMath::Preset* preset = EqMath::findPreset(presetName);
        if (!preset) {
            fail("no preset " + presetName);
            preset = EqMath::findPreset("Flat");
        }
        const int n = std::atoi(s("bands", "10").c_str());
        SoundSettings st;
        st.eqOn = on("eq");
        st.bands = EqMath::presetFor(preset->values, n);
        st.freqs = EqMath::defaultFreqsFor(n);
        st.qs = std::vector<float>(n, EqMath::defaultQ(n));
        st.bass = f("bass", 0);
        st.treble = f("treble", 0);
        st.preamp = f("preamp", 0);
        if (s("autoeq", "") == "demo") st.correction = makeProfile();
        st.autoHeadroom = s("guard", "on") == "on";
        st.replayGainDb = f("rg", 0);
        st.mono = on("mono");
        st.balance = f("balance", 0);
        st.width = f("width", 1);
        st.crossfeed = on("crossfeed");
        st.vocals = f("vocals", 1);
        st.bitPerfect = on("bitperfect");
        return st;
    }
};

std::vector<Case> parseCases() {
    std::vector<Case> out;
    std::ifstream in(gDir + "/chain_scenarios.txt");
    std::string line;
    while (std::getline(in, line)) {
        size_t a = line.find_first_not_of(" \t\r");
        if (a == std::string::npos || line[a] == '#') continue;
        std::istringstream words(line);
        std::string w;
        Case c;
        while (words >> w) {
            const size_t eq = w.find('=');
            if (eq != std::string::npos) c.kv[w.substr(0, eq)] = w.substr(eq + 1);
        }
        out.push_back(c);
    }
    return out;
}

void applyFx(const std::string& fx, SoundChain& chain, int b, int blocks) {
    const float t = static_cast<float>(b) / static_cast<float>(blocks - 1);
    if (fx == "blend") {
        chain.fxLowCut = t;
        chain.fxHighpassHz = b < 4 ? 0.0f : 40.0f + 2000.0f * t;
        chain.fxEchoSend = (b >= 8 && b < 20) ? 0.5f : 0.0f;
        chain.fxEchoMs = 120.0f;
        chain.fxDry = 1.0f - 0.7f * t;
    } else if (fx == "echo") {
        chain.fxEchoMs = 250.0f;
        chain.fxEchoSend = b < 10 ? 0.6f : 0.0f;
        chain.fxDry = b < 10 ? 1.0f : 0.0f;
    }
}

std::vector<float> runChain(const Case& c, const std::vector<float>& input, int inCh) {
    SoundChain chain;
    chain.configure(c.settings(), c.rate());
    const int outCh = inCh == 4 ? 2 : inCh;
    std::vector<float> out(static_cast<size_t>(FRAMES) * outCh);
    std::vector<float> bin(static_cast<size_t>(BLOCK) * inCh), bout(static_cast<size_t>(BLOCK) * outCh);
    const int blocks = (FRAMES + BLOCK - 1) / BLOCK;
    const float gain = c.gain();
    for (int f = 0, b = 0; f < FRAMES; b++) {
        const int n = std::min(BLOCK, FRAMES - f);
        if (b == c.flushAt()) chain.flush();
        applyFx(c.fx(), chain, b, blocks);
        for (int i = 0; i < n * inCh; i++) bin[i] = input[static_cast<size_t>(f) * inCh + i] * gain;
        const int ch = chain.process(bin.data(), inCh, n, bout.data());
        if (ch != outCh) fail(c.name() + ": wrong channel count");
        std::memcpy(out.data() + static_cast<size_t>(f) * outCh, bout.data(), sizeof(float) * n * outCh);
        f += n;
    }
    return out;
}

std::vector<float> runResampler(const std::vector<float>& input, double inRate, double outRate, int changeAt = -1,
                                double rate2 = 0) {
    Resampler r(2);
    r.setRates(inRate, outRate);
    std::vector<float> out;
    std::vector<float> tmp(700 * 2);
    auto pullAll = [&] {
        while (true) {
            const int n = r.pull(tmp.data(), 700);
            if (n == 0) break;
            out.insert(out.end(), tmp.begin(), tmp.begin() + n * 2);
        }
    };
    bool changed = false;
    for (int f = 0; f < FRAMES;) {
        const int n = std::min(1000, FRAMES - f);
        r.push(input.data(), n, f);
        f += n;
        if (changeAt >= 0 && !changed && f >= changeAt) {
            r.setRates(rate2, outRate);
            changed = true;
        }
        pullAll();
    }
    r.drain();
    pullAll();
    return out;
}

// ---------------------------------------------------------------- EqMath facts (eqmath.txt)

struct Fact {
    bool isString = false;
    std::vector<double> nums;
    std::string text;
};
std::map<std::string, Fact> gFacts;

void loadFacts() {
    std::ifstream in(gDir + "/eqmath.txt");
    std::string line;
    while (std::getline(in, line)) {
        const size_t t1 = line.find('\t');
        const size_t t2 = line.find('\t', t1 + 1);
        if (t1 == std::string::npos || t2 == std::string::npos) continue;
        Fact f;
        f.isString = line.substr(t1 + 1, t2 - t1 - 1) == "S";
        const std::string rest = line.substr(t2 + 1);
        if (f.isString) {
            f.text = rest;
        } else {
            std::istringstream ss(rest);
            std::string w;
            while (ss >> w) f.nums.push_back(std::strtod(w.c_str(), nullptr));
        }
        gFacts[line.substr(0, t1)] = f;
    }
    if (gFacts.empty()) fail("no facts in eqmath.txt");
}

const Fact* fact(const std::string& key) {
    auto it = gFacts.find(key);
    if (it == gFacts.end()) {
        fail("eqmath.txt has no " + key);
        return nullptr;
    }
    return &it->second;
}

/** Numbers: relative tolerance for doubles that went through sin/cos/pow (libraries differ in the last bit). */
template <typename T>
void checkNums(const std::string& key, const std::vector<T>& got, double tol, bool relative = false) {
    gChecks++;
    const Fact* f = fact(key);
    if (!f) return;
    if (f->nums.size() != got.size()) {
        fail(key + ": " + std::to_string(got.size()) + " values, Kotlin had " + std::to_string(f->nums.size()));
        return;
    }
    for (size_t i = 0; i < got.size(); i++) {
        const double g = static_cast<double>(got[i]);
        const double w = f->nums[i];
        const double d = std::fabs(g - w);
        const double lim = relative ? tol * std::max(1.0, std::fabs(w)) : tol;
        if (!(d <= lim)) {
            char buf[256];
            std::snprintf(buf, sizeof buf, "%s[%zu]: %.17g, Kotlin %.17g", key.c_str(), i, g, w);
            fail(buf);
            return;
        }
    }
}

void checkStr(const std::string& key, const std::string& got) {
    gChecks++;
    const Fact* f = fact(key);
    if (f && f->text != got) fail(key + ": \"" + got + "\", Kotlin \"" + f->text + "\"");
}

void eqMathFacts(const std::vector<Case>& cases) {
    checkNums("old32", EqMath::old32(), 0.0);
    checkNums("iso31", EqMath::iso31Freqs(), 0.0);
    for (int n : {10, 15, 31, 32, 7}) checkNums("defaultQ." + std::to_string(n), std::vector<float>{EqMath::defaultQ(n)}, 0.0);
    for (const auto& p : EqMath::builtIn()) {
        std::string nm = p.name;
        for (auto& c : nm)
            if (c == ' ') c = '_';
        for (int n : {15, 31}) checkNums("presetFor." + nm + "." + std::to_string(n), EqMath::presetFor(p.values, n), 1e-6);
    }
    for (int i = 0; i < 7; i++) {
        const Fact* in = fact("parseBands." + std::to_string(i) + ".in");
        if (in) checkNums("parseBands." + std::to_string(i), EqMath::parseBands(in->text), 1e-6);
    }
    for (int i = 0;; i++) {
        auto it = gFacts.find("freqLabel." + std::to_string(i) + ".in");
        if (it == gFacts.end()) break;
        checkStr("freqLabel." + std::to_string(i), EqMath::freqLabel(static_cast<float>(it->second.nums[0])));
    }
    for (int i = 0;; i++) {
        auto it = gFacts.find("oneDecimal." + std::to_string(i) + ".in");
        if (it == gFacts.end()) break;
        checkStr("oneDecimal." + std::to_string(i), EqMath::oneDecimal(static_cast<float>(it->second.nums[0])));
    }
    BiquadCoef k{};
    auto coefs = [&] { return std::vector<double>(k.begin(), k.end()); };
    for (double sr : {22050.0, 44100.0, 48000.0, 96000.0, 192000.0}) {
        // Kotlin prints doubles like "44100.0".
        char srs[32];
        std::snprintf(srs, sizeof srs, "%.1f", sr);
        const std::string s = srs;
        Biquad::lowpass(k, 700.0, sr);
        checkNums("biquad.lowpass." + s, coefs(), 1e-13, true);
        Biquad::highpass(k, 180.0, sr);
        checkNums("biquad.highpass." + s, coefs(), 1e-13, true);
        Biquad::peaking(k, 1000.0, 1.1, 4.5, sr);
        checkNums("biquad.peaking." + s, coefs(), 1e-13, true);
        Biquad::peaking(k, 63.0, 4.32, -7.25, sr);
        checkNums("biquad.peaking2." + s, coefs(), 1e-13, true);
        Biquad::shelf(k, 105.0, 6.0, sr, false);
        checkNums("biquad.lowshelf." + s, coefs(), 1e-13, true);
        Biquad::shelf(k, 7500.0, -4.0, sr, true);
        checkNums("biquad.highshelf." + s, coefs(), 1e-13, true);
        Biquad::shelf(k, 180.0, -30.0 * 0.37, sr, false, 0.9);
        checkNums("biquad.lowshelfq." + s, coefs(), 1e-13, true);
        checkNums("biquad.magDb." + s,
                  std::vector<double>{Biquad::magDb(k, 50.0, sr), Biquad::magDb(k, 180.0, sr), Biquad::magDb(k, 5000.0, sr)},
                  1e-9, true);
    }
    const Fact* g = fact("grid");
    if (!g) return;
    std::vector<float> grid(g->nums.begin(), g->nums.end());
    for (const auto& c : cases) {
        const SoundSettings st = c.settings();
        checkNums("guardDb." + c.name(), std::vector<float>{EqMath::guardDb(st, c.rate())}, 1e-5);
        checkNums("responseDb." + c.name(), EqMath::responseDb(st, grid, c.rate()), 1e-4);
        checkNums("responseDbNoCorr." + c.name(), EqMath::responseDb(st, grid, c.rate(), true, false), 1e-4);
    }
}

} // namespace

int main(int argc, char** argv) {
#ifdef SONICA_GOLDEN_DIR
    gDir = SONICA_GOLDEN_DIR;
#endif
    if (argc > 1) gDir = argv[1];
    if (gDir.empty()) {
        std::printf("usage: %s <golden dir>\n", argv[0]);
        return 2;
    }
    std::printf("Comparing the C++ sound code with the Kotlin original (%s)\n", gDir.c_str());

    std::map<std::string, std::pair<int, std::vector<float>>> inputs = {
        {"stereo", {2, readF32("in_stereo.f32")}},
        {"stems", {4, readF32("in_stems.f32")}},
        {"mono", {1, readF32("in_mono.f32")}},
        {"six", {6, readF32("in_six.f32")}},
    };
    const auto cases = parseCases();
    if (cases.empty()) fail("no test cases");
    for (const auto& c : cases) {
        const auto& in = inputs[c.input()];
        // Same tolerance as one step of a 24-bit sample: far below hearing. Most samples are bit-identical; the
        // rest differ only where a maths library rounds sin/cos/pow differently from the JVM in the last bit.
        compareSamples("chain " + c.name(), runChain(c, in.second, in.first), readF32("chain_" + c.name() + ".f32"), 1.2e-7);
    }
    // The untouched cases must be exact: bit-perfect means bit-perfect.
    {
        const auto& in = inputs["stereo"].second;
        for (const char* name : {"flat", "bitperfect"}) {
            gChecks++;
            Case c;
            for (const auto& cc : cases)
                if (cc.name() == name) c = cc;
            if (runChain(c, in, 2) != in) fail(std::string("chain ") + name + " changed the samples");
        }
    }
    const auto& stereo = inputs["stereo"].second;
    compareSamples("resample 44.1k->48k", runResampler(stereo, 44100, 48000), readF32("res_44k_48k.f32"), 1e-6);
    compareSamples("resample 48k->44.1k", runResampler(stereo, 48000, 44100), readF32("res_48k_44k.f32"), 1e-6);
    compareSamples("resample 96k->44.1k", runResampler(stereo, 96000, 44100), readF32("res_96k_44k.f32"), 1e-6);
    compareSamples("resample pitch change", runResampler(stereo, 48000, 44100, 8000, 52800), readF32("res_pitch.f32"), 1e-6);

    {
        const auto vals = readF32("dither_in.f32");
        Dither d;
        std::vector<int32_t> d16, d24, p16, p24, p32;
        for (float v : vals) d16.push_back(d.to16(v, true));
        for (float v : vals) d24.push_back(d.to24(v, true));
        for (float v : vals) p16.push_back(d.to16(v, false));
        for (float v : vals) p24.push_back(d.to24(v, false));
        for (float v : vals) p32.push_back(d.to32(v));
        const std::pair<const char*, std::vector<int32_t>*> all[] = {
            {"dither_16.i32", &d16}, {"dither_24.i32", &d24}, {"plain_16.i32", &p16}, {"plain_24.i32", &p24}, {"plain_32.i32", &p32}};
        for (const auto& [file, got] : all) {
            gChecks++;
            if (*got != readI32(file))
                fail(std::string("dither ") + file + " differs");
            else
                std::printf("ok    dither %-21s identical\n", file);
        }
    }

    loadFacts();
    const int before = gFailures;
    const int checksBefore = gChecks;
    eqMathFacts(cases);
    if (gFailures == before) std::printf("ok    %d EQ maths facts (coefficients, curves, presets, labels)\n", gChecks - checksBefore);

    std::printf("\n%d checks, %d failed\n", gChecks, gFailures);
    return gFailures == 0 ? 0 : 1;
}

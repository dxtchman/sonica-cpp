// The FFmpeg decoder: writes small WAV files, decodes them and checks every sample, the stereo fold-down, karaoke
// stems, sample-exact seeking and the quality tag. Needs no test files: every FFmpeg build reads WAV.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "sonica/decoder.hpp"

using namespace sonica;

namespace {

int gFailures = 0;

void check(bool ok, const std::string& what) {
    std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok) gFailures++;
}

void put32(std::ofstream& o, uint32_t v) { o.write(reinterpret_cast<const char*>(&v), 4); }
void put16(std::ofstream& o, uint16_t v) { o.write(reinterpret_cast<const char*>(&v), 2); }

std::vector<int16_t> makeSamples(int frames, int ch) {
    std::vector<int16_t> s(static_cast<size_t>(frames) * ch);
    uint32_t x = 0x2545F491u;
    for (int f = 0; f < frames; f++)
        for (int c = 0; c < ch; c++) {
            x ^= x << 13; x ^= x >> 17; x ^= x << 5;
            const double tone = 12000.0 * std::sin(f * (0.01 + 0.003 * c));
            s[static_cast<size_t>(f) * ch + c] = static_cast<int16_t>(tone + static_cast<int>(x % 4001) - 2000);
        }
    return s;
}

std::string writeWav(const std::string& name, const std::vector<int16_t>& s, int ch, int rate) {
    const auto path = (std::filesystem::temp_directory_path() / name).string();
    std::ofstream o(path, std::ios::binary);
    const uint32_t bytes = static_cast<uint32_t>(s.size() * 2);
    o.write("RIFF", 4); put32(o, 36 + bytes); o.write("WAVE", 4);
    o.write("fmt ", 4); put32(o, 16); put16(o, 1); put16(o, static_cast<uint16_t>(ch)); put32(o, static_cast<uint32_t>(rate));
    put32(o, static_cast<uint32_t>(rate * ch * 2)); put16(o, static_cast<uint16_t>(ch * 2)); put16(o, 16);
    o.write("data", 4); put32(o, bytes);
    o.write(reinterpret_cast<const char*>(s.data()), bytes);
    return path;
}

std::vector<float> decodeAll(Decoder& d) {
    std::vector<float> out;
    while (d.read(out) > 0) {}
    return out;
}

std::vector<float> toFloat(const std::vector<int16_t>& s) {
    std::vector<float> f(s.size());
    for (size_t i = 0; i < s.size(); i++) f[i] = s[i] * (1.0f / 32768.0f);
    return f;
}

} // namespace

int main() {
    const int rate = 44100;
    const int frames = rate * 3;

    {
        const auto pcm = makeSamples(frames, 2);
        const auto path = writeWav("sonica_stereo.wav", pcm, 2, rate);
        std::string err;
        auto d = Decoder::open(path, {}, &err);
        check(d != nullptr, "opens a stereo WAV " + err);
        if (d) {
            check(d->rate() == rate && d->channels() == 2, "44.1 kHz stereo");
            check(d->format().codec == "WAV" && d->format().bits == 16 && d->format().lossless, "quality tag: " + d->format().label());
            check(std::llabs(d->durationMs() - 3000) <= 1, "3 seconds long");
            check(decodeAll(*d) == toFloat(pcm), "every sample exact");
            const int64_t ms = 1234;
            check(d->seek(ms), "seeks");
            std::vector<float> after;
            d->read(after);
            const size_t at = static_cast<size_t>(ms * rate / 1000) * 2;
            const auto want = toFloat(pcm);
            check(after.size() >= 2 && after[0] == want[at] && after[1] == want[at + 1], "seeking is sample-exact");
            check(std::fabs(d->positionMs() - (ms + (after.size() / 2) * 1000.0 / rate)) < 0.01, "position after a seek");
        }
        std::filesystem::remove(path);
    }
    {
        const auto pcm = makeSamples(rate, 1);
        const auto path = writeWav("sonica_mono.wav", pcm, 1, rate);
        auto d = Decoder::open(path, {}, nullptr);
        bool ok = d != nullptr;
        if (d) {
            const auto got = decodeAll(*d);
            const auto want = toFloat(pcm);
            ok = got.size() == want.size() * 2;
            for (size_t i = 0; ok && i < want.size(); i++) ok = got[i * 2] == want[i] && got[i * 2 + 1] == want[i];
        }
        check(ok, "mono becomes the same on both sides");
        std::filesystem::remove(path);
    }
    for (int ch : {3, 5, 6, 8}) {
        const auto pcm = makeSamples(rate / 2, ch);
        const auto path = writeWav("sonica_surround.wav", pcm, ch, rate);
        auto d = Decoder::open(path, {}, nullptr);
        bool ok = d != nullptr && d->channels() == 2;
        if (ok) {
            const auto src = toFloat(pcm);
            std::vector<float> want;
            remixToStereo(src.data(), rate / 2, ch, want);
            ok = decodeAll(*d) == want;
        }
        check(ok, std::to_string(ch) + " channels fold down to stereo");
        std::filesystem::remove(path);
    }
    {
        const auto pcm = makeSamples(rate / 2, 4);
        const auto path = writeWav("sonica_stems.wav", pcm, 4, rate);
        Decoder::Options o;
        o.stems = true;
        auto d = Decoder::open(path, o, nullptr);
        check(d && d->channels() == 4 && decodeAll(*d) == toFloat(pcm), "karaoke stems stay 4 channels");
        auto plain = Decoder::open(path, {}, nullptr);
        check(plain && plain->channels() == 2, "4 channels that aren't stems fold to stereo");
        std::filesystem::remove(path);
    }
    {
        std::string err;
        auto d = Decoder::open("/nonexistent/song.flac", {}, &err);
        check(d == nullptr && !err.empty(), "a missing file says why: " + err);
    }
    std::printf("\n%d failed\n", gFailures);
    return gFailures == 0 ? 0 : 1;
}

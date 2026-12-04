// The FFmpeg decoder: writes small WAV files, decodes them and checks every sample, the stereo fold-down, karaoke
// stems, sample-exact seeking and the quality tag. Needs no test files: every FFmpeg build reads WAV.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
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

/** Deletes a test file without throwing: on Windows a file still open can't be deleted. */
void removeFile(const std::string& path) {
    std::error_code ec;
    std::filesystem::remove(path, ec);
}

std::vector<float> decodeAll(Decoder& d) {
    std::vector<float> out;
    while (d.read(out) > 0) {}
    return out;
}

/** Where in the full decode `all` the frames `after` (read after a seek) really start, searching ±3000 frames
 *  around `target`. Compares a window well past the first frames (MP3 needs a frame or two to settle). */
long landing(const std::vector<float>& all, const std::vector<float>& after, long target) {
    const long skip = 3000, win = 4096;
    if (static_cast<long>(after.size() / 2) < skip + win) return 999999;
    long best = 999999;
    double bestErr = 1e300;
    for (long d = -3000; d <= 3000; d++) {
        const long at = target + skip + d;
        if (at < 0 || static_cast<size_t>((at + win) * 2) > all.size()) continue;
        double err = 0;
        for (long i = 0; i < win * 2 && err < bestErr; i++) {
            const double e = after[(skip * 2) + i] - all[at * 2 + i];
            err += e * e;
        }
        if (err < bestErr) { bestErr = err; best = d; }
    }
    return best;
}

std::vector<float> toFloat(const std::vector<int16_t>& s) {
    std::vector<float> f(s.size());
    for (size_t i = 0; i < s.size(); i++) f[i] = s[i] * (1.0f / 32768.0f);
    return f;
}

} // namespace

void fileTests(const std::string& dir) {
    {
        // An MP3 with an encoder-delay header: its sound starts 25 ms into its timestamps.
        auto d = Decoder::open(dir + "/lame.mp3", {}, nullptr);
        check(d && d->format().label() == "MP3 64 kbps", "MP3 quality tag like the Kotlin's: " + (d ? d->format().label() : ""));
        const auto all = d ? decodeAll(*d) : std::vector<float>{};
        check(std::labs(static_cast<long>(all.size() / 2) - 132300) < 1200, "MP3 decodes gapless to 3 s (" + std::to_string(all.size() / 2) + " frames)");
        for (int ms : {700, 1000, 1500, 2200}) {
            auto s = Decoder::open(dir + "/lame.mp3", {}, nullptr);
            if (!s) break;
            s->seek(ms);
            std::vector<float> after;
            while (after.size() < 8000 * 2 && s->read(after) > 0) {}
            const long off = landing(all, after, static_cast<long>(ms) * 44100 / 1000);
            check(off == 0, "MP3 seek to " + std::to_string(ms) + " ms lands exactly (off by " + std::to_string(off) + " frames)");
        }
        Decoder::Options o;
        o.startMs = 1000;
        auto s = Decoder::open(dir + "/lame.mp3", o, nullptr);
        std::vector<float> after;
        while (s && after.size() < 8000 * 2 && s->read(after) > 0) {}
        check(landing(all, after, 44100) == 0, "starting an MP3 at 1 s is exact");
    }
    {
        auto d = Decoder::open(dir + "/twostreams.mka", {}, nullptr);
        check(d && d->format().codec == "MP3" && d->rate() == 44100 && d->channels() == 2,
              "two audio tracks: plays the first, like the Kotlin app (" + (d ? d->format().label() : "") + ")");
    }
    {
        auto d = Decoder::open(dir + "/ratechange.mp3", {}, nullptr);
        std::vector<float> all;
        int n = 0;
        while (d && (n = d->read(all)) > 0) {}
        const double secs = all.size() / 2 / 44100.0;
        check(d && n == 0 && secs > 3.9 && secs < 4.3, "a stream that switches from 44.1 to 22.05 kHz keeps its speed (" + std::to_string(secs) + " s of 4)");
    }
    {
        auto d = Decoder::open(dir + "/broken.flac", {}, nullptr);
        check(d && d->format().label() == "FLAC 16-bit 22.0 kHz", "FLAC quality tag like the Kotlin's: " + (d ? d->format().label() : ""));
        std::vector<float> all;
        int n = 0;
        while (d && (n = d->read(all)) > 0) {}
        const double secs = all.size() / 2 / 22050.0;
        check(d && n == 0 && secs > 3.5, "a damaged FLAC plays past the damage to the end (" + std::to_string(secs) + " s of 4)");
    }
    {
        auto d = Decoder::open(dir + "/lame.mp3", {}, nullptr);
        if (d) d->seek(10000000);
        check(d && d->positionMs() <= d->durationMs(), "the position never goes past the end");
        if (d) d->abort();
        std::vector<float> out;
        check(d && d->read(out) == -1, "abort() stops reading");
    }
}

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0); // every line shows even if a check crashes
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
            check(d->format().label() == "WAV 16-bit 44.1 kHz" && d->format().lossless, "quality tag: " + d->format().label());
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
        d.reset(); // close it first: Windows can't delete an open file
        removeFile(path);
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
        d.reset(); // close it first: Windows can't delete an open file
        removeFile(path);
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
        d.reset(); // close it first: Windows can't delete an open file
        removeFile(path);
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
        plain.reset();
        d.reset(); // close them first: Windows can't delete an open file
        removeFile(path);
    }
    {
        std::string err;
        auto d = Decoder::open("/nonexistent/song.flac", {}, &err);
        check(d == nullptr && !err.empty(), "a missing file says why: " + err);
    }
    {
        // Not sound at all (a program or a broken download named .mp3) must not play as noise.
        const auto path = (std::filesystem::temp_directory_path() / "sonica_not_sound.mp3").string();
        {
            std::ofstream o(path, std::ios::binary);
            uint32_t x = 0x9E3779B9u;
            o.write("\x7f" "ELF\x02\x01\x01", 7);
            for (int i = 0; i < 131072; i++) {
                x ^= x << 13; x ^= x >> 17; x ^= x << 5;
                const char c = static_cast<char>(x >> 24);
                o.write(&c, 1);
            }
        }
        std::string err;
        auto d = Decoder::open(path, {}, &err);
        check(d == nullptr, "random bytes are refused, not played: " + err);
        d.reset(); // close it first: Windows can't delete an open file
        removeFile(path);
    }
    {
        check(parseGainTag("-6.54 dB") == -6.54f, "ReplayGain tag -6.54 dB");
        check(parseGainTag("+3,2 dB") == 3.2f, "ReplayGain tag with a decimal comma");
        check(parseGainTag("gain: 30 dB") == 24.0f, "ReplayGain tag clamped to 24 dB");
        check(!parseGainTag("none").has_value(), "no number, no gain");
    }
    if (argc > 1)
        fileTests(argv[1]);
    else
        std::printf("(no test-file folder given: skipping the MP3/FLAC/MKA checks)\n");
    std::printf("\n%d failed\n", gFailures);
    return gFailures == 0 ? 0 : 1;
}

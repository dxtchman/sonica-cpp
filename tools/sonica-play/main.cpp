// sonica-play: the engine's first working path, from the command line. Decodes a song with FFmpeg, runs it
// through the sound chain (the same EQ, clipping guard, limiter and stereo stage as the Kotlin apps) and plays it
// through miniaudio, or writes the result to a WAV file.
//
//   sonica-play song.flac --eq --preset Rock
//   sonica-play song.flac --eq --preset Loudness --bands 31 --width 1.4 --crossfeed
//   sonica-play song.flac --eq --preset Rock --wav out.wav       (no sound card needed)
//   sonica-play --devices
#include <algorithm>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include "sonica/audio_output.hpp"
#include "sonica/decoder.hpp"
#include "sonica/dsp/eq_math.hpp"
#include "sonica/dsp/resampler.hpp"
#include "sonica/dsp/sound_chain.hpp"
#include "sonica/engine_info.hpp"
#include "sonica/ring_buffer.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#else
#include <sys/resource.h>
#endif

using namespace sonica;

namespace {

std::atomic<bool> gStop{false};
void onSignal(int) { gStop = true; }

void usage() {
    std::puts(
        "usage: sonica-play <file or address> [options]\n"
        "  --eq                 turn the equalizer on\n"
        "  --preset NAME        a built-in preset (Rock, Pop, \"Bass boost\", ...; --presets lists them)\n"
        "  --bands 10|15|31     the EQ layout (the preset is stretched to it)\n"
        "  --bass DB --treble DB --preamp DB\n"
        "  --no-guard           turn \"Prevent clipping\" off (the limiter catches peaks instead)\n"
        "  --rg DB              volume leveling in dB; --rg-tag uses the file's own ReplayGain tag\n"
        "  --mono --balance X --width X --crossfeed --vocals X --bitperfect\n"
        "  --start SECONDS      start there\n"
        "  --seconds N          stop after N seconds\n"
        "  --wav FILE           write the result to a 32-bit float WAV instead of playing it\n"
        "  --rate HZ            the WAV's rate (converted with Sonica's resampler)\n"
        "  --device NAME        play on this device (--devices lists them)\n"
        "  --null               play to miniaudio's null device (testing without speakers)\n"
        "  --presets --devices --version");
}

struct Args {
    std::string url;
    SoundSettings s;
    std::string preset = "Flat";
    int bands = 10;
    bool rgTag = false;
    double startS = 0;
    double seconds = 0;
    std::string wav;
    int rate = 0;
    std::string device;
    bool nullOut = false;
};

double peakMemoryMb() {
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS pmc{};
    GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof pmc);
    return pmc.PeakWorkingSetSize / 1048576.0;
#else
    rusage ru{};
    getrusage(RUSAGE_SELF, &ru);
#ifdef __APPLE__
    return ru.ru_maxrss / 1048576.0;
#else
    return ru.ru_maxrss / 1024.0;
#endif
#endif
}

double cpuSeconds() {
#ifdef _WIN32
    FILETIME c, e, k, u;
    GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u);
    auto t = [](FILETIME f) { return (static_cast<uint64_t>(f.dwHighDateTime) << 32 | f.dwLowDateTime) / 1e7; };
    return t(k) + t(u);
#else
    rusage ru{};
    getrusage(RUSAGE_SELF, &ru);
    return ru.ru_utime.tv_sec + ru.ru_stime.tv_sec + (ru.ru_utime.tv_usec + ru.ru_stime.tv_usec) / 1e6;
#endif
}

/** Decoded, shaped and rate-converted sound, a block at a time: the path every song takes. */
class Pipeline {
public:
    Pipeline(Decoder& d, const SoundSettings& s, int outRate) : dec_(d), resampler_(2) {
        chain_.configure(s, d.rate());
        if (outRate != d.rate()) {
            resampler_.setRates(d.rate(), outRate);
            resample_ = true;
        }
    }

    /** Appends up to about a block of stereo frames to out; false at the end of the song (or an error). */
    bool next(std::vector<float>& out) {
        if (done_) return false;
        raw_.clear();
        const int n = dec_.read(raw_);
        if (n < 0) {
            std::fprintf(stderr, "\n%s\n", dec_.error().c_str());
            failed_ = true;
        }
        if (n <= 0) {
            done_ = true;
            if (resample_) {
                resampler_.drain();
                pullResampled(out);
            }
            return !out.empty();
        }
        const int inCh = dec_.channels();
        shaped_.resize(static_cast<size_t>(n) * 2);
        // Untouched sound skips the chain (bit-perfect when nothing is on).
        if (inCh == 2 && chain_.isTransparent(2)) {
            shaped_.assign(raw_.begin(), raw_.begin() + n * 2);
        } else {
            for (int f = 0; f < n; f += kBlock) {
                const int m = std::min(kBlock, n - f);
                chain_.process(raw_.data() + static_cast<size_t>(f) * inCh, inCh, m, shaped_.data() + static_cast<size_t>(f) * 2);
            }
        }
        if (resample_) {
            resampler_.push(shaped_.data(), n);
            pullResampled(out);
        } else {
            out.insert(out.end(), shaped_.begin(), shaped_.begin() + n * 2);
        }
        return true;
    }

    bool failed() const { return failed_; }

private:
    static constexpr int kBlock = 512;
    void pullResampled(std::vector<float>& out) {
        float tmp[1024 * 2];
        int n;
        while ((n = resampler_.pull(tmp, 1024)) > 0) out.insert(out.end(), tmp, tmp + n * 2);
    }

    Decoder& dec_;
    SoundChain chain_;
    Resampler resampler_;
    bool resample_ = false;
    bool done_ = false;
    bool failed_ = false;
    std::vector<float> raw_, shaped_;
};

bool writeWav(const std::string& path, Decoder& dec, const SoundSettings& s, int outRate, double seconds) {
    std::ofstream o(path, std::ios::binary);
    if (!o) {
        std::fprintf(stderr, "Can't write %s\n", path.c_str());
        return false;
    }
    auto put32 = [&](uint32_t v) { o.write(reinterpret_cast<const char*>(&v), 4); };
    auto put16 = [&](uint16_t v) { o.write(reinterpret_cast<const char*>(&v), 2); };
    o.write("RIFF\0\0\0\0WAVEfmt ", 16);
    put32(16); put16(3); put16(2); put32(static_cast<uint32_t>(outRate)); put32(static_cast<uint32_t>(outRate * 8)); put16(8); put16(32);
    o.write("data\0\0\0\0", 8);
    Pipeline p(dec, s, outRate);
    std::vector<float> buf;
    uint64_t frames = 0;
    // A WAV's sizes are 32-bit: stop before 4 GB rather than write a broken file (about 93 min at 96 kHz).
    const uint64_t maxFrames = (0xFFFFFFFFull - 64) / 8;
    uint64_t limit = seconds > 0 ? static_cast<uint64_t>(seconds * outRate) : UINT64_MAX;
    bool truncated = false;
    if (limit > maxFrames) limit = maxFrames;
    const auto t0 = std::chrono::steady_clock::now();
    const double cpu0 = cpuSeconds();
    while (!gStop && frames < limit) {
        buf.clear();
        if (!p.next(buf)) break;
        uint64_t n = buf.size() / 2;
        if (n > limit - frames) {
            n = limit - frames;
            truncated = limit == maxFrames;
        }
        o.write(reinterpret_cast<const char*>(buf.data()), static_cast<std::streamsize>(n * 8));
        frames += n;
    }
    const double wall = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    const double cpu = cpuSeconds() - cpu0;
    const uint32_t bytes = static_cast<uint32_t>(frames * 8);
    o.seekp(4); put32(36 + bytes);
    o.seekp(40); put32(bytes);
    const double audio = static_cast<double>(frames) / outRate;
    std::printf("Wrote %.1f s of sound to %s in %.2f s (%.0fx faster than playing), %.2f s of CPU, peak memory %.1f MB\n",
                audio, path.c_str(), wall, wall > 0 ? audio / wall : 0.0, cpu, peakMemoryMb());
    if (truncated) std::fprintf(stderr, "Stopped at the WAV format's 4 GB limit\n");
    return !p.failed() && o.good();
}

bool play(Decoder& dec, const Args& a) {
    AudioOutput out;
    AudioOutput::Config cfg;
    cfg.sampleRate = dec.rate();
    cfg.channels = 2;
    cfg.deviceId = a.device;
    cfg.nullBackend = a.nullOut;
    std::atomic<uint64_t> played{0};
    std::atomic<uint64_t> gaps{0};       // times the sound ran dry while there was more to come
    std::atomic<bool> producerDone{false};
    std::atomic<bool> wasShort{false};
    FloatRing* ringPtr = nullptr;
    std::string err;
    const bool ok = out.open(cfg, [&](float* o, int frames, int ch) {
        const size_t want = static_cast<size_t>(frames) * ch;
        const size_t got = ringPtr ? ringPtr->read(o, want) : 0;
        if (got < want) {
            std::memset(o + got, 0, (want - got) * sizeof(float));
            // One gap per dry spell (not per callback), and the natural end of the song isn't one.
            if (!producerDone.load(std::memory_order_relaxed) && !wasShort.exchange(true)) gaps++;
        } else {
            wasShort.store(false, std::memory_order_relaxed);
        }
        played += got / ch;
    }, &err);
    if (!ok) {
        std::fprintf(stderr, "%s\n", err.c_str());
        return false;
    }
    const int rate = out.sampleRate();
    // Two seconds of finished sound between the decoder and the card, at the card's rate.
    FloatRing ring(static_cast<size_t>(rate) * 2 * 2);
    ringPtr = &ring;
    std::printf("Playing on %s (%s) at %d Hz%s\n", out.deviceName().c_str(), out.backendName().c_str(), rate,
                rate != dec.rate() ? " (converted by Sonica's resampler)" : "");
    Pipeline p(dec, a.s, rate);
    std::vector<float> buf;
    size_t pending = 0;
    bool more = true;
    auto feed = [&]() -> bool {
        if (pending >= buf.size()) {
            buf.clear();
            pending = 0;
            if (!p.next(buf)) return false;
        }
        pending += ring.write(buf.data() + pending, buf.size() - pending);
        return true;
    };
    // Fill up before starting so the first moments don't stutter.
    while (more && ring.writable() > 0 && pending >= buf.size()) more = feed();
    if (!out.start()) {
        std::fprintf(stderr, "The sound device didn't start\n");
        return false;
    }
    const uint64_t limit = a.seconds > 0 ? static_cast<uint64_t>(a.seconds * rate) : UINT64_MAX;
    const double cpu0 = cpuSeconds();
    const auto t0 = std::chrono::steady_clock::now();
    auto lastShown = t0;
    const size_t lowWater = ring.capacity() / 2;
    bool lost = false;
    while (!gStop && played < limit) {
        if (out.deviceLost()) {
            lost = true;
            break;
        }
        if (more) {
            // Top up in one burst whenever the ring is below half full, then sleep until it next will be:
            // about one wake-up a second instead of fifty.
            if (ring.readable() < lowWater || pending < buf.size()) {
                while (more && ring.writable() > 0) {
                    more = feed();
                    if (pending < buf.size()) break; // ring full
                }
                if (!more) producerDone = true;
            }
            const size_t above = ring.readable() > lowWater ? ring.readable() - lowWater : 0;
            const auto ms = std::clamp<long long>(static_cast<long long>(above / 2 * 1000 / rate), 10, 1000);
            std::this_thread::sleep_for(std::chrono::milliseconds(ms));
        } else if (ring.readable() == 0) {
            break;
        } else {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        const auto now = std::chrono::steady_clock::now();
        if (now - lastShown >= std::chrono::seconds(1)) {
            lastShown = now;
            const double pos = a.startS + static_cast<double>(played) / rate;
            std::printf("\r  %d:%02d / %d:%02d", static_cast<int>(pos) / 60, static_cast<int>(pos) % 60,
                        static_cast<int>(dec.durationMs() / 60000), static_cast<int>(dec.durationMs() / 1000 % 60));
            std::fflush(stdout);
        }
    }
    producerDone = true;
    // Let what the device and the sound server still hold come out before stopping (PulseAudio/PipeWire drop
    // it on stop): the song's last reverb tail.
    if (!gStop && !lost && played < limit) std::this_thread::sleep_for(std::chrono::milliseconds(out.bufferedMs()));
    out.stop();
    const double wall = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    const double cpu = cpuSeconds() - cpu0;
    const double secs = static_cast<double>(played) / rate;
    std::printf("\nPlayed %.1f s", secs);
    if (secs > 0.5 && wall > 0) std::printf("; CPU %.2f%% of one core", 100.0 * cpu / wall);
    std::printf("; peak memory %.1f MB; %llu gaps\n", peakMemoryMb(), static_cast<unsigned long long>(gaps.load()));
    if (lost) std::fprintf(stderr, "The sound device went away\n");
    return !p.failed() && !lost;
}

} // namespace

int main(int argc, char** argv) {
    Args a;
    a.s.eqOn = false;
    for (int i = 1; i < argc; i++) {
        const std::string k = argv[i];
        auto val = [&]() -> std::string {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "%s needs a value\n", k.c_str());
                std::exit(2);
            }
            return argv[++i];
        };
        auto num = [&]() { return static_cast<float>(std::atof(val().c_str())); };
        if (k == "--help" || k == "-h") { usage(); return 0; }
        else if (k == "--version") {
            const auto info = engineInfo();
            std::printf("Sonica engine %s, FFmpeg %s\n", info.version.c_str(), info.ffmpegVersion.c_str());
            return 0;
        }
        else if (k == "--presets") { for (const auto& p : EqMath::builtIn()) std::printf("%-16s %s\n", p.name.c_str(), p.group.c_str()); return 0; }
        else if (k == "--devices") {
            for (const auto& d : AudioOutput::devices()) std::printf("%s%s\n", d.name.c_str(), d.isDefault ? "  (default)" : "");
            return 0;
        }
        else if (k == "--eq") a.s.eqOn = true;
        else if (k == "--preset") a.preset = val();
        else if (k == "--bands") a.bands = std::atoi(val().c_str());
        else if (k == "--bass") a.s.bass = num();
        else if (k == "--treble") a.s.treble = num();
        else if (k == "--preamp") a.s.preamp = num();
        else if (k == "--no-guard") a.s.autoHeadroom = false;
        else if (k == "--rg") a.s.replayGainDb = num();
        else if (k == "--rg-tag") a.rgTag = true;
        else if (k == "--mono") a.s.mono = true;
        else if (k == "--balance") a.s.balance = num();
        else if (k == "--width") a.s.width = num();
        else if (k == "--crossfeed") a.s.crossfeed = true;
        else if (k == "--vocals") a.s.vocals = num();
        else if (k == "--bitperfect") a.s.bitPerfect = true;
        else if (k == "--start") a.startS = std::max(0.0f, num());
        else if (k == "--seconds") a.seconds = num();
        else if (k == "--wav") a.wav = val();
        else if (k == "--rate") a.rate = std::atoi(val().c_str());
        else if (k == "--device") a.device = val();
        else if (k == "--null") a.nullOut = true;
        else if (!k.empty() && k[0] == '-') { std::fprintf(stderr, "Unknown option %s\n", k.c_str()); usage(); return 2; }
        else a.url = k;
    }
    if (a.url.empty()) { usage(); return 2; }
    const EqMath::Preset* preset = EqMath::findPreset(a.preset);
    if (!preset) { std::fprintf(stderr, "No preset called \"%s\" (--presets lists them)\n", a.preset.c_str()); return 2; }
    a.s.bands = EqMath::presetFor(preset->values, a.bands);
    a.s.freqs = EqMath::defaultFreqsFor(a.bands);
    a.s.qs = std::vector<float>(a.s.bands.size(), EqMath::defaultQ(a.bands));

    std::signal(SIGINT, onSignal);
    std::signal(SIGTERM, onSignal);
    Decoder::Options o;
    o.startMs = static_cast<int64_t>(a.startS * 1000);
    std::string err;
    auto dec = Decoder::open(a.url, o, &err);
    if (!dec) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
    if (a.rgTag && dec->tagGainDb()) a.s.replayGainDb = *dec->tagGainDb();
    std::printf("%s: %s, %d:%02d\n", a.url.c_str(), dec->format().label().c_str(), static_cast<int>(dec->durationMs() / 60000),
                static_cast<int>(dec->durationMs() / 1000 % 60));
    if (a.s.eqOn || a.s.correction)
        std::printf("EQ %s (%d bands), Prevent clipping turns it down %.1f dB\n", a.preset.c_str(), a.bands,
                    -EqMath::guardDb(a.s, dec->rate()));
    const bool ok = a.wav.empty() ? play(*dec, a) : writeWav(a.wav, *dec, a.s, a.rate > 0 ? a.rate : dec->rate(), a.seconds);
    return ok ? 0 : 1;
}

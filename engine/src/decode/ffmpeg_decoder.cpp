// Translated from desktop/src/main/kotlin/com/andy/sonica/desktop/audio/Decoder.kt, on FFmpeg's C API directly
// (the Kotlin went through JavaCV's FFmpegFrameGrabber, which does the same steps), plus what the C++ reviews
// found: sample-exact seeks that respect the song's start time, broken frames skipped instead of ending the song,
// a stalled stream that can be cancelled, and a sample-rate change in the middle of a stream.
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>

#include "sonica/decoder.hpp"
#include "sonica/parse.hpp"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
}

namespace sonica {

namespace {

/** Kotlin DesktopEngine's khz(): whole kHz, else one decimal truncated (44100 -> "44.1 kHz", 22050 -> "22.0 kHz"). */
std::string khz(int r) {
    if (r % 1000 == 0) return std::to_string(r / 1000) + " kHz";
    return std::to_string(r / 100 / 10) + "." + std::to_string(r / 100 % 10) + " kHz";
}

} // namespace

std::string SourceFormat::label() const {
    // DesktopEngine.kt: lossless "FLAC 24-bit 96 kHz"; lossy "MP3 320 kbps", or "AAC 44.1 kHz" without a bitrate.
    if (lossless) return codec + " " + std::to_string(bits) + "-bit " + khz(rate);
    return codec + " " + (kbps > 0 ? std::to_string(kbps) + " kbps" : khz(rate));
}

void remixToStereo(const float* src, int frames, int srcCh, std::vector<float>& out) {
    const size_t base = out.size();
    out.resize(base + static_cast<size_t>(frames) * 2);
    float* o = out.data() + base;
    auto get = [&](int fr, int c) { return src[static_cast<size_t>(fr) * srcCh + c]; };
    for (int fr = 0; fr < frames; fr++) {
        float l, r;
        switch (srcCh) {
            case 1: l = get(fr, 0); r = l; break;
            case 2: l = get(fr, 0); r = get(fr, 1); break;
            default: {
                const float k = 0.7071f;
                const float fl = get(fr, 0);
                const float fr2 = get(fr, 1);
                if (srcCh == 3) {
                    const float c = get(fr, 2) * k;
                    l = (fl + c) / (1 + k);
                    r = (fr2 + c) / (1 + k);
                } else if (srcCh == 4) {
                    l = (fl + get(fr, 2) * k) / (1 + k);
                    r = (fr2 + get(fr, 3) * k) / (1 + k);
                } else if (srcCh == 5) {
                    const float c = get(fr, 2) * k;
                    l = (fl + c + get(fr, 3) * k) / (1 + 2 * k);
                    r = (fr2 + c + get(fr, 4) * k) / (1 + 2 * k);
                } else {
                    // 5.1 and up: FL FR FC LFE BL BR (SL SR)
                    const float c = get(fr, 2) * k;
                    float ls = get(fr, 4) * k;
                    float rs = get(fr, 5) * k;
                    if (srcCh >= 8) {
                        ls += get(fr, 6) * k;
                        rs += get(fr, 7) * k;
                    }
                    const float norm = srcCh >= 8 ? 1.0f / (1 + 3 * k) : 1.0f / (1 + 2 * k);
                    l = (fl + c + ls) * norm;
                    r = (fr2 + c + rs) * norm;
                }
            }
        }
        o[fr * 2] = l;
        o[fr * 2 + 1] = r;
    }
}

std::optional<float> parseGainTag(const std::string& text) {
    // The Kotlin: Regex("""-?\d+(?:[.,]\d+)?""").find(it)?.value?.replace(',', '.')?.toFloatOrNull()?.coerceIn(-24f, 24f)
    const size_t n = text.size();
    auto digit = [&](size_t i) { return i < n && std::isdigit(static_cast<unsigned char>(text[i])); };
    for (size_t i = 0; i < n; i++) {
        size_t j = i;
        if (text[j] == '-' && digit(j + 1)) j++;
        if (!digit(j)) continue;
        while (digit(j)) j++;
        if (j < n && (text[j] == '.' || text[j] == ',') && digit(j + 1)) {
            j++;
            while (digit(j)) j++;
        }
        std::string num = text.substr(i, j - i);
        std::replace(num.begin(), num.end(), ',', '.');
        char* end = nullptr;
        const float g = strtofC(num.c_str(), &end);
        if (end == num.c_str() || std::isnan(g)) return std::nullopt;
        return std::clamp(g, -24.0f, 24.0f);
    }
    return std::nullopt;
}

namespace {

std::string avError(int err) {
    char buf[AV_ERROR_MAX_STRING_SIZE] = {};
    av_strerror(err, buf, sizeof buf);
    return buf;
}

/** After this many broken frames in a row the song really is unreadable. */
constexpr int kMaxBadFrames = 100;
/** After a seek that landed past the spot (fast MP3 seeking guesses), seek this much earlier, up to 4 times. */
constexpr int64_t kSeekBackUs = 500000;

class FfmpegDecoder final : public Decoder {
public:
    ~FfmpegDecoder() override {
        av_frame_free(&frame_);
        av_packet_free(&packet_);
        swr_free(&swr_);
        av_channel_layout_uninit(&swrLayout_);
        avcodec_free_context(&codec_);
        avformat_close_input(&fmt_);
    }

    bool open(const std::string& url, const Options& o, std::string* error) {
        stems_ = o.stems;
        fmt_ = avformat_alloc_context();
        if (!fmt_) return failed(error, "Out of memory");
        // Lets abort() (from another thread) cancel anything FFmpeg is waiting on.
        fmt_->interrupt_callback.callback = &FfmpegDecoder::interrupted;
        fmt_->interrupt_callback.opaque = this;
        AVDictionary* opts = nullptr;
        // With an FFmpeg that has network protocols (Linux distributions, vcpkg) FFmpeg can read an address itself
        // and reconnect if the network drops. Sonica's own small FFmpeg reads files; the engine fetches songs.
        av_dict_set(&opts, "reconnect", "1", 0);
        av_dict_set(&opts, "reconnect_streamed", "1", 0);
        av_dict_set(&opts, "reconnect_on_network_error", "1", 0);
        av_dict_set(&opts, "reconnect_delay_max", "10", 0);
        av_dict_set(&opts, "rw_timeout", "20000000", 0);
        av_dict_set(&opts, "user_agent", "Sonica/0.3", 0);
        if (!o.headers.empty()) av_dict_set(&opts, "headers", o.headers.c_str(), 0);
        // MP3 fast seeking jumps by the file's table of contents or its bitrate (one read, no reading through
        // the file), but then labels the landing with the asked-for time, so it can be a frame (26 ms) off.
        // Exact by default; fast only when asked (a song still downloading, where reading through would wait).
        if (o.fastSeek) av_dict_set(&opts, "fflags", "fastseek", 0);
        int err = avformat_open_input(&fmt_, url.c_str(), nullptr, &opts);
        av_dict_free(&opts);
        if (err < 0) return failed(error, "Can't open: " + avError(err)); // fmt_ is freed and nulled on failure
        // FFmpeg keeps probing until it is sure. Still unsure about a file bigger than 64 KB means it isn't sound
        // (a program or a broken download renamed .mp3 would otherwise play as a burst of noise). Small files are
        // let through: FFmpeg is also unsure about real MP3s only one to three frames long.
        if (fmt_->probe_score < AVPROBE_SCORE_RETRY && fmt_->pb && avio_size(fmt_->pb) > 65536)
            return failed(error, "Not a sound file");
        if ((err = avformat_find_stream_info(fmt_, nullptr)) < 0) return failed(error, "Can't read: " + avError(err));
        // The first audio stream, as JavaCV (and so the Kotlin app) picks it.
        for (unsigned i = 0; i < fmt_->nb_streams; i++) {
            const AVCodecParameters* par = fmt_->streams[i]->codecpar;
            if (par->codec_type == AVMEDIA_TYPE_AUDIO && par->codec_id != AV_CODEC_ID_NONE) {
                stream_ = static_cast<int>(i);
                break;
            }
        }
        if (stream_ < 0) return failed(error, "No sound in this file");
        AVStream* st = fmt_->streams[stream_];
        const AVCodec* dec = avcodec_find_decoder(st->codecpar->codec_id);
        if (!dec) return failed(error, std::string("Can't decode ") + avcodec_get_name(st->codecpar->codec_id));
        codec_ = avcodec_alloc_context3(dec);
        if (!codec_) return failed(error, "Out of memory");
        avcodec_parameters_to_context(codec_, st->codecpar);
        codec_->pkt_timebase = st->time_base;
        if ((err = avcodec_open2(codec_, dec, nullptr)) < 0) return failed(error, "Can't decode: " + avError(err));
        frame_ = av_frame_alloc();
        packet_ = av_packet_alloc();
        if (!frame_ || !packet_) return failed(error, "Out of memory");
        rate_ = codec_->sample_rate > 0 ? codec_->sample_rate : 44100;
        srcCh_ = std::max(1, codec_->ch_layout.nb_channels);
        outCh_ = (srcCh_ == 4 && stems_) ? 4 : 2;
        // Where the song's sound starts in its own timestamps (MP3s with an encoder-delay header start at 25 ms).
        startSample_ = st->start_time != AV_NOPTS_VALUE ? av_rescale_q(st->start_time, st->time_base, AVRational{1, rate_}) : 0;
        formatStartUs_ = fmt_->start_time != AV_NOPTS_VALUE ? fmt_->start_time : 0;
        describe(st);
        readGainTag(st);
        if (fmt_->duration > 0) durationMs_ = fmt_->duration / 1000;
        // Everything else is ignored, so the demuxer doesn't hand over cover-art or video packets.
        for (unsigned i = 0; i < fmt_->nb_streams; i++)
            if (static_cast<int>(i) != stream_) fmt_->streams[i]->discard = AVDISCARD_ALL;
        if (o.startMs > 0) seek(o.startMs);
        return true;
    }

    int rate() const override { return rate_; }
    int channels() const override { return outCh_; }
    int64_t durationMs() const override { return durationMs_; }
    const SourceFormat& format() const override { return format_; }
    std::optional<float> tagGainDb() const override { return tagGain_; }
    const std::string& error() const override { return error_; }
    void abort() override { aborted_.store(true, std::memory_order_relaxed); }

    double positionMs() const override {
        const double p = baseMs_ + (rate_ > 0 ? framesOut_ * 1000.0 / rate_ : 0.0);
        return durationMs_ > 0 ? std::clamp(p, 0.0, static_cast<double>(durationMs_)) : std::max(0.0, p);
    }

    int read(std::vector<float>& out) override {
        while (true) {
            if (aborted_.load(std::memory_order_relaxed)) return fail("Stopped");
            int err = avcodec_receive_frame(codec_, frame_);
            if (err >= 0) {
                badFrames_ = 0;
                const int n = convert(out);
                av_frame_unref(frame_);
                if (n > 0) return n;
                continue;
            }
            if (err == AVERROR_EOF) return flushResampler(out);
            if (err != AVERROR(EAGAIN)) {
                // A broken frame in the middle of a song (FFmpeg reports FLAC's here): skip it, like every player.
                if (++badFrames_ < kMaxBadFrames) continue;
                return fail("Decoding failed: " + avError(err));
            }
            if (draining_) return flushResampler(out);
            err = av_read_frame(fmt_, packet_);
            if (err == AVERROR_EXIT) return fail("Stopped");
            if (err < 0) {
                // A connection that died also ends the input: tell that apart from the song's real end.
                if (fmt_->pb && fmt_->pb->error < 0 && fmt_->pb->error != AVERROR_EOF)
                    return fail("Reading failed: " + avError(fmt_->pb->error));
                if (err == AVERROR_EOF || (fmt_->pb && avio_feof(fmt_->pb))) {
                    draining_ = true;
                    avcodec_send_packet(codec_, nullptr);
                    continue;
                }
                return fail("Reading failed: " + avError(err));
            }
            if (packet_->stream_index == stream_) {
                // A broken packet: skip it, the decoder resynchronises on the next one.
                (void)avcodec_send_packet(codec_, packet_);
            }
            av_packet_unref(packet_);
        }
    }

    bool seek(int64_t ms) override {
        if (ms < 0) ms = 0;
        seekUs_ = ms * 1000 + formatStartUs_; // AV_TIME_BASE is microseconds, counted from the file's start
        seekRetries_ = 0;
        if (!seekTo(seekUs_)) return false;
        // The demuxer lands on a packet at or before the spot: what comes before it is dropped as it's decoded.
        skipToSample_ = startSample_ + ms * rate_ / 1000;
        baseMs_ = static_cast<double>(ms);
        framesOut_ = 0;
        return true;
    }

private:
    static int interrupted(void* opaque) {
        return static_cast<FfmpegDecoder*>(opaque)->aborted_.load(std::memory_order_relaxed) ? 1 : 0;
    }

    bool seekTo(int64_t us) {
        if (avformat_seek_file(fmt_, -1, INT64_MIN, us, us, 0) < 0 &&
            avformat_seek_file(fmt_, -1, INT64_MIN, us, INT64_MAX, 0) < 0)
            return false;
        avcodec_flush_buffers(codec_);
        if (swr_) swr_init(swr_); // forget any samples held for resampling
        draining_ = false;
        return true;
    }

    bool failed(std::string* error, const std::string& msg) {
        error_ = msg;
        if (error) *error = msg;
        return false;
    }

    int fail(const std::string& msg) {
        error_ = msg;
        return -1;
    }

    void describe(AVStream* st) {
        const AVCodecParameters* par = st->codecpar;
        const std::string name = avcodec_get_name(par->codec_id);
        static const char* losslessNames[] = {"flac", "alac", "wavpack", "ape", "tta", "mlp", "truehd", "wmalossless"};
        bool lossless = name.rfind("pcm_", 0) == 0;
        for (const char* l : losslessNames) lossless = lossless || name == l;
        const int raw = par->bits_per_raw_sample;
        const int coded = par->bits_per_coded_sample;
        const int bits = !lossless ? 0 : raw > 0 ? raw : coded > 0 ? coded : 16;
        const int64_t br = par->bit_rate > 0 ? par->bit_rate : codec_->bit_rate;
        std::string label;
        if (name.rfind("pcm_", 0) == 0)
            label = "WAV";
        else if (name == "mp3float" || name == "mp3")
            label = "MP3";
        else if (name.rfind("aac", 0) == 0)
            label = "AAC";
        else if (name == "libopus" || name == "opus")
            label = "Opus";
        else if (name == "vorbis")
            label = "Vorbis";
        else {
            label = name;
            for (auto& c : label) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        }
        format_ = SourceFormat{label, codec_->sample_rate, bits, srcCh_, static_cast<int>(br / 1000), lossless};
    }

    void readGainTag(AVStream* st) {
        const AVDictionaryEntry* e = av_dict_get(st->metadata, "REPLAYGAIN_TRACK_GAIN", nullptr, 0);
        if (!e) e = av_dict_get(fmt_->metadata, "REPLAYGAIN_TRACK_GAIN", nullptr, 0);
        if (e && e->value) tagGain_ = parseGainTag(e->value);
    }

    /** (Re)builds the converter to interleaved floats at the song's rate when the frames' format changes. */
    bool ensureResampler() {
        const int fmt = frame_->format;
        const int ch = std::max(1, frame_->ch_layout.nb_channels);
        const int inRate = frame_->sample_rate > 0 ? frame_->sample_rate : rate_;
        if (swr_ && fmt == swrFormat_ && ch == srcCh_ && inRate == swrInRate_ &&
            av_channel_layout_compare(&frame_->ch_layout, &swrLayout_) == 0)
            return true;
        swr_free(&swr_);
        av_channel_layout_uninit(&swrLayout_);
        srcCh_ = ch;
        // Same channels in and out (the fold-down to stereo is Sonica's own, below); the rate only changes when
        // a stream switches rate mid-way (internet radio, joined files), so the song keeps its speed.
        if (swr_alloc_set_opts2(&swr_, &frame_->ch_layout, AV_SAMPLE_FMT_FLT, rate_, &frame_->ch_layout,
                                static_cast<AVSampleFormat>(fmt), inRate, 0, nullptr) < 0 ||
            swr_init(swr_) < 0) {
            swr_free(&swr_);
            return false;
        }
        av_channel_layout_copy(&swrLayout_, &frame_->ch_layout);
        swrFormat_ = fmt;
        swrInRate_ = inRate;
        return true;
    }

    /** The frame in frame_ as interleaved floats at its own channel count, then stereo (or stems). */
    int convert(std::vector<float>& out) {
        const int frames = frame_->nb_samples;
        if (frames <= 0 || !ensureResampler()) return 0;
        const int cap = swr_get_out_samples(swr_, frames);
        tmp_.resize(static_cast<size_t>(std::max(cap, frames)) * srcCh_);
        uint8_t* dst[1] = {reinterpret_cast<uint8_t*>(tmp_.data())};
        const int got = swr_convert(swr_, dst, std::max(cap, frames), const_cast<const uint8_t**>(frame_->extended_data), frames);
        if (got <= 0) return 0;
        // Float files can hold NaN or infinity; one such sample would ride through the bit-perfect path or the
        // resampler to the speakers. Silence instead (finite samples are untouched).
        const auto sf = static_cast<AVSampleFormat>(frame_->format);
        if (sf == AV_SAMPLE_FMT_FLT || sf == AV_SAMPLE_FMT_FLTP || sf == AV_SAMPLE_FMT_DBL || sf == AV_SAMPLE_FMT_DBLP) {
            for (size_t i = 0, n = static_cast<size_t>(got) * srcCh_; i < n; i++)
                if (!std::isfinite(tmp_[i])) tmp_[i] = 0.0f;
        }
        int from = 0;
        if (skipToSample_ >= 0) {
            // After a seek: drop what comes before the asked-for spot.
            const int64_t pts = frame_->best_effort_timestamp;
            if (pts != AV_NOPTS_VALUE) {
                const AVRational tb = fmt_->streams[stream_]->time_base;
                const int64_t start = av_rescale_q(pts, tb, AVRational{1, rate_});
                const int64_t drop = skipToSample_ - start;
                if (drop < 0 && seekRetries_ < 4) {
                    // Landed past the spot (a guess from the MP3's bitrate): go back further and decode forward.
                    seekRetries_++;
                    seekTo(std::max(formatStartUs_, seekUs_ - kSeekBackUs * seekRetries_));
                    return 0;
                }
                if (drop < 0) {
                    // Still past it: start here, and say where that really is.
                    baseMs_ = static_cast<double>(start - startSample_) * 1000.0 / rate_;
                    framesOut_ = 0;
                }
                if (drop >= got) return 0;
                if (drop > 0) from = static_cast<int>(drop);
            }
            skipToSample_ = -1;
        }
        return emit(tmp_.data() + static_cast<size_t>(from) * srcCh_, got - from, out);
    }

    /** At the end: what the converter still holds (only when a stream changed rate). */
    int flushResampler(std::vector<float>& out) {
        if (!swr_ || swrInRate_ == rate_) return 0;
        const int cap = swr_get_out_samples(swr_, 0);
        if (cap <= 0) return 0;
        tmp_.resize(static_cast<size_t>(cap) * srcCh_);
        uint8_t* dst[1] = {reinterpret_cast<uint8_t*>(tmp_.data())};
        const int got = swr_convert(swr_, dst, cap, nullptr, 0);
        return got > 0 ? emit(tmp_.data(), got, out) : 0;
    }

    int emit(const float* src, int n, std::vector<float>& out) {
        if (n <= 0) return 0;
        if (srcCh_ == outCh_) {
            out.insert(out.end(), src, src + static_cast<size_t>(n) * outCh_);
        } else if (outCh_ == 4) {
            // A stems file whose channel count changed: the music on the instrumental pair, no vocals.
            std::vector<float>& st = stereoTmp_;
            st.clear();
            remixToStereo(src, n, srcCh_, st);
            const size_t base = out.size();
            out.resize(base + static_cast<size_t>(n) * 4, 0.0f);
            for (int i = 0; i < n; i++) {
                out[base + i * 4] = st[i * 2];
                out[base + i * 4 + 1] = st[i * 2 + 1];
            }
        } else {
            remixToStereo(src, n, srcCh_, out);
        }
        framesOut_ += n;
        return n;
    }

    AVFormatContext* fmt_ = nullptr;
    AVCodecContext* codec_ = nullptr;
    SwrContext* swr_ = nullptr;
    AVChannelLayout swrLayout_{};
    int swrFormat_ = -1;
    int swrInRate_ = 0;
    AVFrame* frame_ = nullptr;
    AVPacket* packet_ = nullptr;
    int stream_ = -1;
    bool stems_ = false;
    bool draining_ = false;
    int badFrames_ = 0;
    std::atomic<bool> aborted_{false};
    int rate_ = 44100;
    int srcCh_ = 2;
    int outCh_ = 2;
    int64_t durationMs_ = 0;
    int64_t startSample_ = 0;
    int64_t formatStartUs_ = 0;
    int64_t seekUs_ = 0;
    int seekRetries_ = 0;
    SourceFormat format_;
    std::optional<float> tagGain_;
    std::string error_;
    std::vector<float> tmp_;
    std::vector<float> stereoTmp_;
    int64_t skipToSample_ = -1;
    double baseMs_ = 0;
    int64_t framesOut_ = 0;
};

} // namespace

std::unique_ptr<Decoder> Decoder::open(const std::string& url, const Options& options, std::string* error) {
    static const bool quiet = [] {
        av_log_set_level(AV_LOG_FATAL); // the decoder reports problems itself; skipped broken frames are not news
        return true;
    }();
    (void)quiet;
    auto d = std::make_unique<FfmpegDecoder>();
    if (!d->open(url, options, error)) return nullptr;
    return d;
}

} // namespace sonica

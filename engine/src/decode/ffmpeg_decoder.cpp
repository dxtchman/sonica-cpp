// Translated from desktop/src/main/kotlin/com/andy/sonica/desktop/audio/Decoder.kt, on FFmpeg's C API directly
// (the Kotlin went through JavaCV's FFmpegFrameGrabber, which does the same steps).
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <regex>

#include "sonica/decoder.hpp"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
}

namespace sonica {

std::string SourceFormat::label() const {
    std::string s = codec;
    if (lossless && bits > 0) s += " " + std::to_string(bits) + "-bit";
    if (rate > 0) {
        const int khz10 = (rate + 50) / 100; // 44100 -> 441
        s += " " + std::to_string(khz10 / 10) + (khz10 % 10 ? "." + std::to_string(khz10 % 10) : "") + " kHz";
    }
    if (!lossless && kbps > 0) s += " " + std::to_string(kbps) + " kbps";
    return s;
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

namespace {

std::string avError(int err) {
    char buf[AV_ERROR_MAX_STRING_SIZE] = {};
    av_strerror(err, buf, sizeof buf);
    return buf;
}

class FfmpegDecoder final : public Decoder {
public:
    ~FfmpegDecoder() override {
        av_frame_free(&frame_);
        av_packet_free(&packet_);
        swr_free(&swr_);
        avcodec_free_context(&codec_);
        avformat_close_input(&fmt_);
    }

    bool open(const std::string& url, const Options& o, std::string* error) {
        stems_ = o.stems;
        AVDictionary* opts = nullptr;
        // FFmpeg reads the server's stream itself and reconnects if the network drops.
        av_dict_set(&opts, "reconnect", "1", 0);
        av_dict_set(&opts, "reconnect_streamed", "1", 0);
        av_dict_set(&opts, "reconnect_on_network_error", "1", 0);
        av_dict_set(&opts, "reconnect_delay_max", "10", 0);
        av_dict_set(&opts, "rw_timeout", "20000000", 0);
        av_dict_set(&opts, "user_agent", "Sonica/0.3", 0);
        if (!o.headers.empty()) av_dict_set(&opts, "headers", o.headers.c_str(), 0);
        // MP3: jump by the file's table of contents or its constant bitrate (one read) instead of reading
        // through it to find the spot.
        av_dict_set(&opts, "fflags", "fastseek", 0);
        int err = avformat_open_input(&fmt_, url.c_str(), nullptr, &opts);
        av_dict_free(&opts);
        if (err < 0) return failed(error, "Can't open: " + avError(err));
        if ((err = avformat_find_stream_info(fmt_, nullptr)) < 0) return failed(error, "Can't read: " + avError(err));
        const AVCodec* dec = nullptr;
        stream_ = av_find_best_stream(fmt_, AVMEDIA_TYPE_AUDIO, -1, -1, &dec, 0);
        if (stream_ < 0 || !dec) return failed(error, "No sound in this file");
        AVStream* st = fmt_->streams[stream_];
        codec_ = avcodec_alloc_context3(dec);
        if (!codec_) return failed(error, "Out of memory");
        avcodec_parameters_to_context(codec_, st->codecpar);
        codec_->pkt_timebase = st->time_base;
        if ((err = avcodec_open2(codec_, dec, nullptr)) < 0) return failed(error, "Can't decode: " + avError(err));
        frame_ = av_frame_alloc();
        packet_ = av_packet_alloc();
        rate_ = codec_->sample_rate > 0 ? codec_->sample_rate : 44100;
        srcCh_ = std::max(1, codec_->ch_layout.nb_channels);
        outCh_ = (srcCh_ == 4 && stems_) ? 4 : 2;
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
    double positionMs() const override { return baseMs_ + (rate_ > 0 ? framesOut_ * 1000.0 / rate_ : 0.0); }

    int read(std::vector<float>& out) override {
        while (true) {
            int err = avcodec_receive_frame(codec_, frame_);
            if (err >= 0) {
                const int n = convert(out);
                av_frame_unref(frame_);
                if (n > 0) return n;
                continue;
            }
            if (err == AVERROR_EOF) return 0;
            if (err != AVERROR(EAGAIN)) return fail("Decoding failed: " + avError(err));
            if (draining_) return 0;
            err = av_read_frame(fmt_, packet_);
            if (err == AVERROR_EOF || (err < 0 && avio_feof(fmt_->pb))) {
                draining_ = true;
                avcodec_send_packet(codec_, nullptr);
                continue;
            }
            if (err < 0) return fail("Reading failed: " + avError(err));
            if (packet_->stream_index == stream_) {
                err = avcodec_send_packet(codec_, packet_);
                // A broken packet in the middle of a song: skip it, like every player does.
                (void)err;
            }
            av_packet_unref(packet_);
        }
    }

    bool seek(int64_t ms) override {
        const int64_t ts = ms * 1000; // AV_TIME_BASE is microseconds
        const int err = avformat_seek_file(fmt_, -1, INT64_MIN, ts, ts, 0);
        if (err < 0 && avformat_seek_file(fmt_, -1, INT64_MIN, ts, INT64_MAX, 0) < 0) return false;
        avcodec_flush_buffers(codec_);
        draining_ = false;
        // The demuxer lands on a packet at or before the spot: what comes before it is dropped as it's decoded.
        skipToSample_ = ms * rate_ / 1000;
        baseMs_ = static_cast<double>(ms);
        framesOut_ = 0;
        return true;
    }

private:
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
        if (!e || !e->value) return;
        static const std::regex number(R"(-?\d+(?:[.,]\d+)?)");
        std::cmatch m;
        if (!std::regex_search(e->value, m, number)) return;
        std::string v = m.str();
        std::replace(v.begin(), v.end(), ',', '.');
        char* end = nullptr;
        const float g = std::strtof(v.c_str(), &end);
        if (end == v.c_str()) return;
        tagGain_ = std::clamp(g, -24.0f, 24.0f);
    }

    /** The frame in frame_ as interleaved floats at its own channel count, then stereo (or stems). */
    int convert(std::vector<float>& out) {
        const int frames = frame_->nb_samples;
        if (frames <= 0) return 0;
        if (!swr_ || frame_->format != swrFormat_ || frame_->ch_layout.nb_channels != srcCh_) {
            swr_free(&swr_);
            srcCh_ = std::max(1, frame_->ch_layout.nb_channels);
            AVChannelLayout layout;
            av_channel_layout_copy(&layout, &frame_->ch_layout);
            if (swr_alloc_set_opts2(&swr_, &layout, AV_SAMPLE_FMT_FLT, rate_, &layout,
                                    static_cast<AVSampleFormat>(frame_->format), rate_, 0, nullptr) < 0 ||
                swr_init(swr_) < 0) {
                av_channel_layout_uninit(&layout);
                swr_free(&swr_);
                return 0;
            }
            av_channel_layout_uninit(&layout);
            swrFormat_ = frame_->format;
        }
        tmp_.resize(static_cast<size_t>(frames) * srcCh_);
        uint8_t* dst[1] = {reinterpret_cast<uint8_t*>(tmp_.data())};
        const int got = swr_convert(swr_, dst, frames, const_cast<const uint8_t**>(frame_->extended_data), frames);
        if (got <= 0) return 0;
        int from = 0;
        int n = got;
        if (skipToSample_ >= 0) {
            // After a seek: drop what comes before the asked-for spot.
            const int64_t pts = frame_->best_effort_timestamp;
            if (pts != AV_NOPTS_VALUE) {
                const AVRational tb = fmt_->streams[stream_]->time_base;
                const int64_t start = av_rescale_q(pts, tb, AVRational{1, rate_});
                const int64_t drop = skipToSample_ - start;
                if (drop >= got) return 0;
                if (drop > 0) from = static_cast<int>(drop);
            }
            skipToSample_ = -1;
            n = got - from;
        }
        const float* src = tmp_.data() + static_cast<size_t>(from) * srcCh_;
        if (srcCh_ == outCh_) {
            out.insert(out.end(), src, src + static_cast<size_t>(n) * outCh_);
        } else {
            remixToStereo(src, n, srcCh_, out);
        }
        framesOut_ += n;
        return n;
    }

    AVFormatContext* fmt_ = nullptr;
    AVCodecContext* codec_ = nullptr;
    SwrContext* swr_ = nullptr;
    int swrFormat_ = -1;
    AVFrame* frame_ = nullptr;
    AVPacket* packet_ = nullptr;
    int stream_ = -1;
    bool stems_ = false;
    bool draining_ = false;
    int rate_ = 44100;
    int srcCh_ = 2;
    int outCh_ = 2;
    int64_t durationMs_ = 0;
    SourceFormat format_;
    std::optional<float> tagGain_;
    std::string error_;
    std::vector<float> tmp_;
    int64_t skipToSample_ = -1;
    double baseMs_ = 0;
    int64_t framesOut_ = 0;
};

} // namespace

std::unique_ptr<Decoder> Decoder::open(const std::string& url, const Options& options, std::string* error) {
    static const bool quiet = [] {
        av_log_set_level(AV_LOG_ERROR);
        return true;
    }();
    (void)quiet;
    auto d = std::make_unique<FfmpegDecoder>();
    if (!d->open(url, options, error)) return nullptr;
    return d;
}

} // namespace sonica

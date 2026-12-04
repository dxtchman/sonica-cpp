// One song decoded by FFmpeg: at the song's own sample rate (no resampling here), as floats, stereo (mono is
// doubled, surround folded down; 4-channel karaoke stems stay 4). MP3/AAC encoder padding is trimmed by FFmpeg so
// albums are gapless. Seeking is sample-exact (also for MP3s, whose sound starts 25 ms into their timestamps).
// Broken frames are skipped; a song only fails when it really can't be read.
//
// Translated from desktop/src/main/kotlin/com/andy/sonica/desktop/audio/Decoder.kt. The Kotlin decoder ran on its
// own thread; here the decoder is a plain object and the player decides which thread reads it.
#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace sonica {

/** What a song really is, for the player's quality tag ("FLAC 24-bit 96 kHz"). */
struct SourceFormat {
    std::string codec;
    int rate = 0;
    int bits = 0;
    int channels = 0;
    int kbps = 0;
    bool lossless = false;
    /** "FLAC 24-bit 96 kHz", "MP3 320 kbps". */
    std::string label() const;
};

class Decoder {
public:
    struct Options {
        /** A 4-channel file is karaoke stems (instrumental L/R, vocals L/R) and stays 4 channels. */
        bool stems = false;
        /** Extra HTTP headers for a stream ("Name: value\r\n" each). */
        std::string headers;
        int64_t startMs = 0;
        /** MP3: seek by the table of contents / bitrate without reading through the file (for a song that is
         *  still downloading). Faster, but a seek can land up to a frame (26 ms) off. Off = sample-exact. */
        bool fastSeek = false;
    };

    /**
     * Opens a file (a UTF-8 path). An address (http/https) works only with an FFmpeg that has network protocols
     * (Linux distributions, vcpkg); Sonica's own small FFmpeg reads files, and the engine will hand it songs it
     * fetched itself. Returns null and sets error when it can't be played.
     */
    static std::unique_ptr<Decoder> open(const std::string& url, const Options& options, std::string* error);

    virtual ~Decoder() = default;
    /** Sample rate (the song's own). */
    virtual int rate() const = 0;
    /** 2, or 4 for karaoke stems. */
    virtual int channels() const = 0;
    virtual int64_t durationMs() const = 0;
    virtual const SourceFormat& format() const = 0;
    /** The file's own ReplayGain track gain in dB, if tagged. */
    virtual std::optional<float> tagGainDb() const = 0;
    /** Decodes the next piece and appends its frames (interleaved floats) to out. Returns the frames added; 0 at
     *  the end of the song; -1 on an error (see error()). */
    virtual int read(std::vector<float>& out) = 0;
    /** Jumps to ms; the next read starts exactly there. */
    virtual bool seek(int64_t ms) = 0;
    /** Where the next frame read is, in ms (within the song's length). */
    virtual double positionMs() const = 0;
    /** From any thread: stops whatever FFmpeg is waiting on (a stalled stream); read() then returns -1. */
    virtual void abort() = 0;
    virtual const std::string& error() const = 0;
};

/**
 * Mono doubled; surround folded to stereo (ITU: centre and surrounds at -3 dB, the LFE left out). Exactly the
 * Kotlin remix, in float. srcCh channels of interleaved src in, stereo appended to out.
 */
void remixToStereo(const float* src, int frames, int srcCh, std::vector<float>& out);

/** A REPLAYGAIN_TRACK_GAIN tag ("-6.54 dB") as dB within ±24, like the Kotlin's regex; nothing if no number. */
std::optional<float> parseGainTag(const std::string& text);

} // namespace sonica

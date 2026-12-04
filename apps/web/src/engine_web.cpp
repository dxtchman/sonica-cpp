// The whole engine compiled to WebAssembly (sonica-engine.js + sonica-engine.wasm): the sound chain plus FFmpeg
// decoding. For now it only proves that the engine and FFmpeg compile, link and decode on the web; the web
// player's real decode API (songs decoded here and fed to the AudioWorklet) comes in a later stage. The sound
// chain's C API (sonica.h) is exported too.
#include <cmath>
#include <string>
#include <vector>

#include "sonica/engine_info.hpp"
#include "sonica/sonica.h"

#ifdef SONICA_HAS_FFMPEG
#include "sonica/decoder.hpp"
#endif

namespace {

std::string jsonString(const std::string& s) {
    std::string out = "\"";
    for (const char c : s) {
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (static_cast<unsigned char>(c) < 0x20) {
            out += ' ';
        } else {
            out += c;
        }
    }
    return out + "\"";
}

} // namespace

extern "C" {

/** "Sonica 0.1.0, FFmpeg 8.1.3" (or ", no FFmpeg" when built with SONICA_WITH_FFMPEG=OFF). */
SONICA_API const char* sonica_web_engine_info(void) {
    static std::string text;
    const sonica::EngineInfo i = sonica::engineInfo();
    text = "Sonica " + i.version + (i.ffmpeg ? ", FFmpeg " + i.ffmpegVersion : ", no FFmpeg");
    return text.c_str();
}

/**
 * A smoke test of the decoder: opens path (in Emscripten's file system), decodes all of it and describes it as
 * one line of JSON: {"ok":true,"label":"WAV 16-bit 44.1 kHz","rate":44100,"channels":2,"durationMs":3000,
 * "frames":132300,"peak":0.5}, or {"ok":false,"error":"..."}. The string lives until the next call.
 */
SONICA_API const char* sonica_web_probe(const char* path) {
    static std::string json;
#ifdef SONICA_HAS_FFMPEG
    std::string error;
    auto d = sonica::Decoder::open(path ? path : "", {}, &error);
    if (!d) {
        json = "{\"ok\":false,\"error\":" + jsonString(error) + "}";
        return json.c_str();
    }
    std::vector<float> buf;
    long long frames = 0;
    double peak = 0;
    for (;;) {
        buf.clear();
        const int n = d->read(buf);
        if (n < 0) {
            json = "{\"ok\":false,\"error\":" + jsonString(d->error()) + "}";
            return json.c_str();
        }
        if (n == 0) break;
        frames += n;
        for (const float v : buf) peak = std::fmax(peak, std::fabs(static_cast<double>(v)));
    }
    json = "{\"ok\":true,\"label\":" + jsonString(d->format().label()) + ",\"rate\":" + std::to_string(d->rate()) +
           ",\"channels\":" + std::to_string(d->channels()) + ",\"durationMs\":" + std::to_string(d->durationMs()) +
           ",\"frames\":" + std::to_string(frames) + ",\"peak\":" + std::to_string(peak) + "}";
#else
    (void)path;
    json = "{\"ok\":false,\"error\":\"built without FFmpeg\"}";
#endif
    return json.c_str();
}

} // extern "C"

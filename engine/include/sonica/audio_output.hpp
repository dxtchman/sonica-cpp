// Sound out to the speakers through miniaudio: WASAPI on Windows, Core Audio on the Mac and iPhone, PipeWire /
// PulseAudio / ALSA on Linux, AAudio / OpenSL ES on Android. The web plays through an AudioWorklet instead.
//
// The engine asks for the song's own sample rate. When the device can't run at it, the output opens at the
// device's rate and the engine converts with its own resampler (the same one on every platform), never
// miniaudio's, so the sound stays identical everywhere.
#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace sonica {

struct OutputDeviceInfo {
    std::string id;   // stable for the session; empty = the system default
    std::string name;
    bool isDefault = false;
};

class AudioOutput {
public:
    /** Called on the sound card's thread: fill frames frames of interleaved floats. Must never block. */
    using Render = std::function<void(float* out, int frames, int channels)>;

    struct Config {
        /** The rate to ask for; 0 = the device's own. */
        int sampleRate = 0;
        int channels = 2;
        /** From devices(); empty = the system default. */
        std::string deviceId;
        /** Windows: WASAPI exclusive mode (bit-perfect). */
        bool exclusive = false;
        /** How much sound the card is handed at a time: bigger is lighter on the CPU, smaller reacts faster. */
        int periodMs = 40;
        /** Low-latency mode (Room Tune measuring); music uses the battery-friendly default. */
        bool lowLatency = false;
        /** Testing: miniaudio's null device (no sound card needed, the clock still runs). */
        bool nullBackend = false;
    };

    AudioOutput();
    ~AudioOutput();
    AudioOutput(const AudioOutput&) = delete;
    AudioOutput& operator=(const AudioOutput&) = delete;

    bool open(const Config& config, Render render, std::string* error);
    bool start();
    void stop();
    void close();
    bool isOpen() const;

    /** The rate the samples must be at (the device's, when it couldn't take the asked-for one). */
    int sampleRate() const;
    int channels() const;
    /** True once the device stopped on its own (unplugged, sound server restarted): reopen or give up. */
    bool deviceLost() const;
    /** How long sound handed to the device takes to come out of it (its buffers), for draining at the end. */
    int bufferedMs() const;
    /** "PipeWire", "PulseAudio", "WASAPI", "Core Audio", ... */
    std::string backendName() const;
    std::string deviceName() const;

    static std::vector<OutputDeviceInfo> devices();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace sonica

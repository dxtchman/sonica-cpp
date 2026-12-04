#include "sonica/audio_output.hpp"

#include <atomic>
#include <cstring>

#include "miniaudio_config.h"

namespace sonica {

namespace {

/** The one context setup, for playing and for listing devices alike. */
ma_context_config contextConfig(bool listingOnly) {
    ma_context_config cc = ma_context_config_init();
    cc.alsa.useVerboseDeviceEnumeration = MA_FALSE;
    cc.pulse.pApplicationName = "Sonica";
    // iPhone: a music player's audio session (not miniaudio's default play-and-record, which would move music
    // to the speaker or to call-quality Bluetooth); just listing devices must not touch the session at all.
    cc.coreaudio.sessionCategory = ma_ios_session_category_playback;
    cc.coreaudio.noAudioSessionActivate = listingOnly ? MA_TRUE : MA_FALSE;
    return cc;
}

} // namespace

struct AudioOutput::Impl {
    ma_context context{};
    bool contextOk = false;
    ma_device device{};
    bool deviceOk = false;
    Render render;
    int channels = 2;
    std::string deviceName;
    std::atomic<bool> lost{false};
    /** Our own stop() also sends "stopped": only a stop we didn't ask for means the device is gone. */
    std::atomic<bool> stopping{false};

    static void callback(ma_device* dev, void* out, const void*, ma_uint32 frames) {
        auto* self = static_cast<Impl*>(dev->pUserData);
        auto* o = static_cast<float*>(out);
        if (self->render)
            self->render(o, static_cast<int>(frames), self->channels);
        else
            std::memset(o, 0, sizeof(float) * frames * self->channels);
    }

    static void notified(const ma_device_notification* n) {
        auto* self = static_cast<Impl*>(n->pDevice->pUserData);
        if (n->type == ma_device_notification_type_stopped && !self->stopping.load(std::memory_order_relaxed))
            self->lost.store(true, std::memory_order_relaxed);
    }

    bool initContext(bool nullBackend, std::string* error) {
        if (contextOk) return true;
        const ma_context_config cc = contextConfig(false);
        ma_backend nullOnly[] = {ma_backend_null};
        const ma_result r = nullBackend ? ma_context_init(nullOnly, 1, &cc, &context) : ma_context_init(nullptr, 0, &cc, &context);
        if (r != MA_SUCCESS) {
            if (error) *error = std::string("No sound system: ") + ma_result_description(r);
            return false;
        }
        contextOk = true;
        return true;
    }

    ma_result initDevice(const Config& c, int rate, const ma_device_id* id) {
        ma_device_config dc = ma_device_config_init(ma_device_type_playback);
        dc.playback.format = ma_format_f32;
        dc.playback.channels = static_cast<ma_uint32>(c.channels);
        dc.playback.pDeviceID = id;
        dc.playback.shareMode = c.exclusive ? ma_share_mode_exclusive : ma_share_mode_shared;
        dc.sampleRate = static_cast<ma_uint32>(rate);
        dc.periodSizeInMilliseconds = static_cast<ma_uint32>(c.periodMs);
        dc.dataCallback = &Impl::callback;
        dc.notificationCallback = &Impl::notified;
        dc.pUserData = this;
        // Music doesn't need the low-latency path; it costs battery (Android AAudio's fast mode, small buffers).
        dc.performanceProfile = c.lowLatency ? ma_performance_profile_low_latency : ma_performance_profile_conservative;
        // miniaudio would switch the CPU to flush-to-zero inside its callback; the JVM never does, so any sound
        // work done in the callback would stop matching the Kotlin. Leave the CPU's maths alone.
        dc.noDisableDenormals = MA_TRUE;
        // The engine's limiter already keeps everything under -0.3 dBFS; bit-perfect output must not be touched.
        dc.noClip = MA_TRUE;
        dc.noPreSilencedOutputBuffer = MA_TRUE;
        // Sonica converts rates itself; miniaudio's own converter is a fallback that should never run.
        dc.resampling.algorithm = ma_resample_algorithm_linear;
        dc.aaudio.usage = ma_aaudio_usage_media;
        dc.aaudio.contentType = ma_aaudio_content_type_music;
        dc.wasapi.noAutoConvertSRC = MA_TRUE;
        return ma_device_init(&context, &dc, &device);
    }
};

AudioOutput::AudioOutput() : impl_(std::make_unique<Impl>()) {}

AudioOutput::~AudioOutput() {
    close();
    if (impl_->contextOk) ma_context_uninit(&impl_->context);
}

bool AudioOutput::open(const Config& config, Render render, std::string* error) {
    close();
    if (!impl_->initContext(config.nullBackend, error)) return false;
    impl_->render = std::move(render);
    impl_->channels = config.channels;

    // The chosen device, by name. One that isn't there (unplugged) is an error, not a silent switch to another.
    ma_device_id chosen{};
    const ma_device_id* id = nullptr;
    if (!config.deviceId.empty()) {
        ma_device_info* infos = nullptr;
        ma_uint32 count = 0;
        if (ma_context_get_devices(&impl_->context, &infos, &count, nullptr, nullptr) == MA_SUCCESS) {
            for (ma_uint32 i = 0; i < count; i++) {
                if (config.deviceId == infos[i].name) {
                    chosen = infos[i].id;
                    id = &chosen;
                    break;
                }
            }
        }
        if (!id) {
            if (error) *error = "The sound device \"" + config.deviceId + "\" isn't there";
            return false;
        }
    }
    impl_->lost.store(false);

    ma_result r = impl_->initDevice(config, config.sampleRate, id);
    if (r != MA_SUCCESS) {
        if (error) *error = std::string("Can't open the sound device: ") + ma_result_description(r);
        return false;
    }
    impl_->deviceOk = true;
    // The device runs at another rate: open it at that rate so the engine's resampler does the converting.
    const ma_uint32 internal = impl_->device.playback.internalSampleRate;
    if (config.sampleRate != 0 && internal != 0 && internal != static_cast<ma_uint32>(config.sampleRate)) {
        ma_device_uninit(&impl_->device);
        impl_->deviceOk = false;
        r = impl_->initDevice(config, static_cast<int>(internal), id);
        if (r != MA_SUCCESS) {
            if (error) *error = std::string("Can't open the sound device: ") + ma_result_description(r);
            return false;
        }
        impl_->deviceOk = true;
    }
    impl_->deviceName = impl_->device.playback.name;
    return true;
}

bool AudioOutput::start() {
    impl_->stopping.store(false);
    return impl_->deviceOk && ma_device_start(&impl_->device) == MA_SUCCESS;
}

void AudioOutput::stop() {
    impl_->stopping.store(true);
    if (impl_->deviceOk) ma_device_stop(&impl_->device);
}

void AudioOutput::close() {
    impl_->stopping.store(true);
    if (impl_->deviceOk) {
        ma_device_uninit(&impl_->device);
        impl_->deviceOk = false;
    }
}

bool AudioOutput::isOpen() const { return impl_->deviceOk; }

bool AudioOutput::deviceLost() const { return impl_->lost.load(std::memory_order_relaxed); }

int AudioOutput::bufferedMs() const {
    if (!impl_->deviceOk) return 0;
    const auto& p = impl_->device.playback;
    const ma_uint32 rate = p.internalSampleRate ? p.internalSampleRate : 48000;
    // Its periods, plus the sound server's own share (PulseAudio/PipeWire), which miniaudio doesn't report.
    return static_cast<int>(1000ull * p.internalPeriodSizeInFrames * p.internalPeriods / rate) + 60;
}

int AudioOutput::sampleRate() const { return impl_->deviceOk ? static_cast<int>(impl_->device.sampleRate) : 0; }

int AudioOutput::channels() const { return impl_->channels; }

std::string AudioOutput::backendName() const {
    return impl_->contextOk ? ma_get_backend_name(impl_->context.backend) : "";
}

std::string AudioOutput::deviceName() const { return impl_->deviceName; }

std::vector<OutputDeviceInfo> AudioOutput::devices() {
    std::vector<OutputDeviceInfo> out;
    ma_context ctx;
    const ma_context_config cc = contextConfig(true);
    if (ma_context_init(nullptr, 0, &cc, &ctx) != MA_SUCCESS) return out;
    ma_device_info* infos = nullptr;
    ma_uint32 count = 0;
    if (ma_context_get_devices(&ctx, &infos, &count, nullptr, nullptr) == MA_SUCCESS) {
        for (ma_uint32 i = 0; i < count; i++) out.push_back({infos[i].name, infos[i].name, infos[i].isDefault != 0});
    }
    ma_context_uninit(&ctx);
    return out;
}

} // namespace sonica

#include "sonica/audio_output.hpp"

#include <cstring>

#include "miniaudio_config.h"

namespace sonica {

struct AudioOutput::Impl {
    ma_context context{};
    bool contextOk = false;
    ma_device device{};
    bool deviceOk = false;
    Render render;
    int channels = 2;
    std::string deviceName;

    static void callback(ma_device* dev, void* out, const void*, ma_uint32 frames) {
        auto* self = static_cast<Impl*>(dev->pUserData);
        auto* o = static_cast<float*>(out);
        if (self->render)
            self->render(o, static_cast<int>(frames), self->channels);
        else
            std::memset(o, 0, sizeof(float) * frames * self->channels);
    }

    bool initContext(bool nullBackend, std::string* error) {
        if (contextOk) return true;
        ma_context_config cc = ma_context_config_init();
        // Never pop up "which device?" dialogs or grab exclusive control behind the user's back.
        cc.alsa.useVerboseDeviceEnumeration = MA_FALSE;
        cc.pulse.pApplicationName = "Sonica";
        cc.coreaudio.sessionCategory = ma_ios_session_category_playback;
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
        dc.pUserData = this;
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

    // The chosen device, by name.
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
    }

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

bool AudioOutput::start() { return impl_->deviceOk && ma_device_start(&impl_->device) == MA_SUCCESS; }

void AudioOutput::stop() {
    if (impl_->deviceOk) ma_device_stop(&impl_->device);
}

void AudioOutput::close() {
    if (impl_->deviceOk) {
        ma_device_uninit(&impl_->device);
        impl_->deviceOk = false;
    }
}

bool AudioOutput::isOpen() const { return impl_->deviceOk; }

int AudioOutput::sampleRate() const { return impl_->deviceOk ? static_cast<int>(impl_->device.sampleRate) : 0; }

int AudioOutput::channels() const { return impl_->channels; }

std::string AudioOutput::backendName() const {
    return impl_->contextOk ? ma_get_backend_name(impl_->context.backend) : "";
}

std::string AudioOutput::deviceName() const { return impl_->deviceName; }

std::vector<OutputDeviceInfo> AudioOutput::devices() {
    std::vector<OutputDeviceInfo> out;
    ma_context ctx;
    if (ma_context_init(nullptr, 0, nullptr, &ctx) != MA_SUCCESS) return out;
    ma_device_info* infos = nullptr;
    ma_uint32 count = 0;
    if (ma_context_get_devices(&ctx, &infos, &count, nullptr, nullptr) == MA_SUCCESS) {
        for (ma_uint32 i = 0; i < count; i++) out.push_back({infos[i].name, infos[i].name, infos[i].isDefault != 0});
    }
    ma_context_uninit(&ctx);
    return out;
}

} // namespace sonica

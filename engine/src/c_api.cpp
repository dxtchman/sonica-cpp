// The C interface (sonica.h) over the C++ engine.
#include "sonica/sonica.h"

#include <algorithm>
#include <new>

#include "sonica/dsp/eq_math.hpp"
#include "sonica/dsp/sound_chain.hpp"

using namespace sonica;

struct sonica_chain {
    SoundChain chain;
};

namespace {

SoundSettings toSettings(const sonica_sound_settings& c) {
    SoundSettings s;
    s.eqOn = c.eq_on != 0;
    const int n = std::clamp(c.band_count, 0, SONICA_MAX_BANDS);
    s.bands.assign(c.bands, c.bands + n);
    s.freqs.assign(c.freqs, c.freqs + n);
    s.qs.assign(c.qs, c.qs + n);
    s.bass = c.bass;
    s.treble = c.treble;
    s.preamp = c.preamp;
    s.autoHeadroom = c.auto_headroom != 0;
    s.replayGainDb = c.replay_gain_db;
    s.mono = c.mono != 0;
    s.balance = c.balance;
    s.width = c.width;
    s.crossfeed = c.crossfeed != 0;
    s.vocals = c.vocals;
    s.bitPerfect = c.bit_perfect != 0;
    return s;
}

void setLayout(sonica_sound_settings* s, const std::vector<float>& bands, int n) {
    const auto freqs = EqMath::defaultFreqsFor(n);
    const float q = EqMath::defaultQ(n);
    s->band_count = std::min<int>(static_cast<int>(freqs.size()), SONICA_MAX_BANDS);
    for (int i = 0; i < SONICA_MAX_BANDS; i++) {
        const bool used = i < s->band_count;
        s->bands[i] = used && i < static_cast<int>(bands.size()) ? bands[i] : 0.0f;
        s->freqs[i] = used ? freqs[i] : 0.0f;
        s->qs[i] = used ? q : 0.0f;
    }
}

} // namespace

extern "C" {

const char* sonica_version(void) { return "0.1.0"; }

void sonica_settings_default(sonica_sound_settings* s) {
    if (!s) return;
    const SoundSettings d;
    *s = sonica_sound_settings{};
    s->eq_on = d.eqOn;
    setLayout(s, d.bands, 10);
    s->auto_headroom = d.autoHeadroom;
    s->width = d.width;
    s->vocals = d.vocals;
}

int sonica_settings_preset(sonica_sound_settings* s, int preset, int band_count) {
    const auto& all = EqMath::builtIn();
    if (!s || preset < 0 || preset >= static_cast<int>(all.size())) return -1;
    if (band_count != 10 && band_count != 15 && band_count != 31) return -1;
    setLayout(s, EqMath::presetFor(all[preset].values, band_count), band_count);
    return 0;
}

int sonica_preset_count(void) { return static_cast<int>(EqMath::builtIn().size()); }

const char* sonica_preset_name(int preset) {
    const auto& all = EqMath::builtIn();
    return preset >= 0 && preset < static_cast<int>(all.size()) ? all[preset].name.c_str() : "";
}

const char* sonica_preset_group(int preset) {
    const auto& all = EqMath::builtIn();
    return preset >= 0 && preset < static_cast<int>(all.size()) ? all[preset].group.c_str() : "";
}

float sonica_guard_db(const sonica_sound_settings* s, double sample_rate) {
    return s ? EqMath::guardDb(toSettings(*s), sample_rate) : 0.0f;
}

sonica_chain* sonica_chain_new(void) { return new (std::nothrow) sonica_chain(); }

void sonica_chain_free(sonica_chain* c) { delete c; }

void sonica_chain_configure(sonica_chain* c, const sonica_sound_settings* s, double sample_rate) {
    if (c && s) c->chain.configure(toSettings(*s), sample_rate);
}

int sonica_chain_process(sonica_chain* c, const float* in, int in_channels, int frames, float* out) {
    if (!c || frames < 0 || (frames > 0 && (!in || !out))) return in_channels == 4 ? 2 : std::clamp(in_channels, 1, 8);
    if (frames == 0) {
        float dummy = 0; // a 0-frame call still updates the effects' state, as in the Kotlin
        return c->chain.process(in ? in : &dummy, in_channels, 0, out ? out : &dummy);
    }
    return c->chain.process(in, in_channels, frames, out);
}

int sonica_chain_is_transparent(const sonica_chain* c, int channels) { return c ? c->chain.isTransparent(channels) : 1; }

int sonica_chain_altered(const sonica_chain* c) { return c && c->chain.altered() ? 1 : 0; }

void sonica_chain_prepare_fx(sonica_chain* c) {
    if (c) c->chain.prepareFx();
}

void sonica_chain_flush(sonica_chain* c) {
    if (c) c->chain.flush();
}

void sonica_chain_set_fx(sonica_chain* c, float low_cut, float highpass_hz, float echo_send, float echo_ms, float dry) {
    if (!c) return;
    c->chain.fxLowCut = low_cut;
    c->chain.fxHighpassHz = highpass_hz;
    c->chain.fxEchoSend = echo_send;
    c->chain.fxEchoMs = echo_ms;
    c->chain.fxDry = dry;
}

} // extern "C"

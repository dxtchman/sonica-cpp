// Translated from shared/common/com/andy/sonica/Dsp.kt (class SoundChain).
#include "sonica/dsp/sound_chain.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "sonica/kt.hpp"

namespace sonica {

using kt::PI;

void SoundChain::configure(const SoundSettings& in, double sampleRate) {
    configured_ = true;
    // Sonica's own rule: a NaN/Inf level from corrupt settings means "as recorded" (the Kotlin would make every
    // sample NaN). Valid settings are untouched.
    SoundSettings s = in;
    auto finiteOr = [](float v, float d) { return std::isfinite(v) ? v : d; };
    s.preamp = finiteOr(s.preamp, 0.0f);
    s.replayGainDb = finiteOr(s.replayGainDb, 0.0f);
    s.balance = finiteOr(s.balance, 0.0f);
    s.width = finiteOr(s.width, 1.0f);
    s.vocals = finiteOr(s.vocals, 1.0f);
    if (s.correction) s.correction->preamp = finiteOr(s.correction->preamp, 0.0f);
    sr_ = sampleRate > 0 ? sampleRate : 44100.0;
    const bool bp = s.bitPerfect;
    const bool on = s.eqOn && !bp;
    // Headphone correction is its own switch: it stays on even with the EQ off.
    const AutoEqProfile* ap = (s.correction && !bp) ? &*s.correction : nullptr;
    EqMath::design(sr_, coef_.data(), active_.data(), on, ap, s.bands, s.freqs, s.qs, s.bass, s.treble);
    activeList_.clear();
    for (int i = 0; i < kCount; i++)
        if (active_[i]) activeList_.push_back(i);
    filtering_ = !activeList_.empty();
    // Prevent clipping: turn down by exactly the curve's highest boost (the whole chain, so the headphone
    // correction's own preamp isn't counted twice). Off: the user's preamp and the correction's.
    const double pre = on ? static_cast<double>(s.preamp) : 0.0;
    double db;
    if (s.autoHeadroom) {
        db = s.replayGainDb + pre -
             std::max(0.0, (filtering_ ? EqMath::peakDb(coef_.data(), active_.data(), kCount, sr_) : 0.0) + pre);
    } else {
        db = s.replayGainDb + pre + (ap ? ap->preamp : 0.0f);
    }
    gain_ = bp ? 1.0 : std::pow(10.0, db / 20.0);
    monoOn_ = s.mono && !bp;
    const double bal = bp ? 0.0 : static_cast<double>(kt::coerceIn(s.balance, -1.0f, 1.0f));
    balL_ = bal > 0 ? 1.0 - bal : 1.0;
    balR_ = bal < 0 ? 1.0 + bal : 1.0;
    widthNow_ = bp ? 1.0 : kt::coerceIn(static_cast<double>(s.width), 0.0, 2.0);
    crossfeedOn_ = s.crossfeed && !bp;
    cfA_ = std::exp(-2.0 * PI * 700.0 / sr_);
    limRelease_ = std::exp(-1.0 / (0.06 * sr_));
    vocalTarget_ = bp ? 1.0 : kt::coerceIn(static_cast<double>(s.vocals), 0.0, 1.0);
}

void SoundChain::prepareFx() {
    if (echo_[0].empty()) {
        echo_[0].assign(kEchoLen, 0.0f);
        echo_[1].assign(kEchoLen, 0.0f);
    }
}

void SoundChain::flush() {
    for (auto& st : state_) st.fill(0.0);
    cfL_ = 0.0;
    cfR_ = 0.0;
    limEnv_ = 0.0;
    for (auto& f : fxS_) f.fill(0.0);
    if (echoDirty_) {
        for (auto& e : echo_) std::fill(e.begin(), e.end(), 0.0f);
        echoDirty_ = false;
    }
    echoTail_ = 0;
}

void SoundChain::tidyState() {
    // A value under 1e-200 can't change any float output (it is far below half a step of anything a float
    // sample brings in, and below float's smallest number), so zeroing it keeps the output bit-identical.
    constexpr double kTiny = 1e-200;
    bool bad = !std::isfinite(limEnv_) || !std::isfinite(cfL_) || !std::isfinite(cfR_);
    auto tidy = [&](double& v) {
        if (!std::isfinite(v)) bad = true;
        else if (std::fabs(v) < kTiny) v = 0.0;
    };
    for (auto& st : state_)
        for (int i : activeList_) {
            tidy(st[i * 2]);
            tidy(st[i * 2 + 1]);
        }
    for (auto& f : fxS_)
        for (auto& v : f) tidy(v);
    tidy(cfL_);
    tidy(cfR_);
    tidy(limEnv_);
    if (bad) flush(); // one broken sample costs one block, not the rest of the song
}

bool SoundChain::fxOn() const {
    return fxLowCut > 0.001f || fxHighpassHz > 1.0f || fxEchoSend > 0.001f || fxDry < 0.999f || echoTail_ > 0;
}

bool SoundChain::isTransparent(int channels) const {
    if (!configured_) return true;
    const bool widthOn = std::fabs(widthNow_ - 1.0) > 0.01;
    const bool stereoFx = channels >= 2 && (monoOn_ || balL_ != 1.0 || balR_ != 1.0 || widthOn || crossfeedOn_);
    return channels != 4 && !filtering_ && std::fabs(gain_ - 1.0) < 1e-4 && !stereoFx && !fxOn();
}

int SoundChain::process(const float* input, int inCh, int frames, float* out) {
    const bool stems = inCh == 4;
    const int ch = stems ? 2 : kt::coerceIn(inCh, 1, 8);
    const double lowCut = fxLowCut;
    const double hp = fxHighpassHz;
    const double send = fxEchoSend;
    const double dry = fxDry;
    if (send > 0.001) echoTail_ = kt::toInt(sr_ * 4);
    const bool fx = lowCut > 0.001 || hp > 1.0 || send > 0.001 || dry < 0.999 || echoTail_ > 0;
    if (lowCut > 0.001) Biquad::shelf(fxShelfK_, 180.0, -30.0 * lowCut, sr_, false);
    if (hp > 1.0) Biquad::highpass(fxHpK_, std::min(hp, sr_ * 0.4), sr_);
    const int delay = kt::coerceIn(kt::toInt(fxEchoMs * sr_ / 1000), 1, kEchoLen - 1);
    const bool widthOn = std::fabs(widthNow_ - 1.0) > 0.01;
    const bool stereoFx = ch >= 2 && (monoOn_ || balL_ != 1.0 || balR_ != 1.0 || widthOn || crossfeedOn_);
    const double g = gain_;
    const bool limit = filtering_ || g > 1.0 || stems || widthOn || crossfeedOn_;
    altered_ = filtering_ || std::fabs(g - 1.0) > 1e-4 || stereoFx || stems || fx;
    if (!altered_) {
        if (out != input) std::memmove(out, input, sizeof(float) * static_cast<size_t>(frames) * ch);
        return ch;
    }
    if (echoTail_ > 0) {
        prepareFx(); // already done off the audio thread when the player called prepareFx()
        echoDirty_ = true;
    }
    const int* act = activeList_.data();
    const int nAct = static_cast<int>(activeList_.size());
    double* x = x_;
    int ip = 0;
    int op = 0;
    for (int f = 0; f < frames; f++) {
        if (stems) {
            const double il = input[ip];
            const double ir = input[ip + 1];
            const double vl = input[ip + 2];
            const double vr = input[ip + 3];
            ip += 4;
            vocalNow_ += (vocalTarget_ - vocalNow_) * (22.0 / sr_);
            x[0] = il + vocalNow_ * vl;
            x[1] = ir + vocalNow_ * vr;
        } else {
            for (int c = 0; c < ch; c++) x[c] = input[ip + c];
            ip += ch;
        }
        if (monoOn_ && ch >= 2) {
            const double m = (x[0] + x[1]) * 0.5;
            x[0] = m;
            x[1] = m;
        }
        if (widthOn && ch >= 2) {
            const double m = (x[0] + x[1]) * 0.5;
            const double sd = (x[0] - x[1]) * 0.5 * widthNow_;
            x[0] = m + sd;
            x[1] = m - sd;
        }
        if (crossfeedOn_ && ch >= 2) {
            // Lows of each side, a little into the other; mono content (same on both sides) is untouched.
            cfL_ = x[0] + cfA_ * (cfL_ - x[0]);
            cfR_ = x[1] + cfA_ * (cfR_ - x[1]);
            const double d = 0.35 * (cfR_ - cfL_);
            x[0] += d;
            x[1] -= d;
        }
        double peak = 0.0;
        for (int c = 0; c < ch; c++) {
            double v = x[c];
            if (filtering_) {
                double* s = state_[c].data();
                for (int a = 0; a < nAct; a++) {
                    const int i = act[a];
                    const BiquadCoef& k = coef_[i];
                    const int j = i * 2;
                    const double y = k[0] * v + s[j];
                    s[j] = k[1] * v - k[3] * y + s[j + 1];
                    s[j + 1] = k[2] * v - k[4] * y;
                    v = y;
                }
            }
            if (fx && c < 2) {
                double* fs = fxS_[c].data();
                if (lowCut > 0.001) {
                    const BiquadCoef& k = fxShelfK_;
                    const double y = k[0] * v + fs[0];
                    fs[0] = k[1] * v - k[3] * y + fs[1];
                    fs[1] = k[2] * v - k[4] * y;
                    v = y;
                }
                if (hp > 1.0) {
                    const BiquadCoef& k = fxHpK_;
                    const double y = k[0] * v + fs[2];
                    fs[2] = k[1] * v - k[3] * y + fs[3];
                    fs[3] = k[2] * v - k[4] * y;
                    v = y;
                }
                if (echoTail_ > 0) {
                    float* buf = echo_[c].data();
                    const double d = buf[(echoPos_ - delay + kEchoLen) % kEchoLen];
                    buf[echoPos_] = static_cast<float>(v * send + d * 0.55);
                    v = v * dry + d;
                } else {
                    v *= dry;
                }
            }
            v *= g;
            if (ch >= 2) {
                if (c == 0)
                    v *= balL_;
                else if (c == 1)
                    v *= balR_;
            }
            x[c] = v;
            const double a = std::fabs(v);
            if (a > peak) peak = a;
        }
        if (echoTail_ > 0) {
            echoPos_ = (echoPos_ + 1) % kEchoLen;
            if (send <= 0.001) echoTail_--;
        }
        double lg = 1.0;
        if (limit || fx) {
            limEnv_ = peak > limEnv_ ? peak : limEnv_ * limRelease_;
            if (limEnv_ > LIMIT) lg = LIMIT / limEnv_;
        }
        for (int c = 0; c < ch; c++) out[op + c] = static_cast<float>(x[c] * lg);
        op += ch;
    }
    if (stems && vocalTarget_ >= 0.999 && vocalNow_ >= 0.9995) vocalNow_ = 1.0;
    tidyState();
    return ch;
}

} // namespace sonica

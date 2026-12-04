// Translated from shared/common/com/andy/sonica/Resample.kt (class Resampler).
#include "sonica/dsp/resampler.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "sonica/kt.hpp"

namespace sonica {

using kt::PI;

bool Resampler::passthrough() const { return std::fabs(inRate_ - outRate_) < 1e-9; }

void Resampler::setRates(double input, double output) {
    inRate_ = input;
    outRate_ = output;
    step_ = input / output;
    // Downsampling: the filter's cutoff drops to the output's Nyquist so nothing folds back.
    const double c = 0.95 * std::min(1.0, output / input);
    if (std::fabs(c - cutoff_) > cutoff_ * 0.005 || table_.empty()) build(c);
}

double Resampler::bessel0(double x) {
    double sum = 1.0;
    double term = 1.0;
    const double q = x * x / 4;
    int k = 1;
    while (k < 200) {
        term *= q / (static_cast<double>(k) * k);
        sum += term;
        if (term < sum * 1e-17) break;
        k++;
    }
    return sum;
}

void Resampler::build(double c) {
    cutoff_ = c;
    const int oldHalf = half_;
    half_ = kt::toInt(std::ceil(ZERO_CROSSINGS / c));
    width_ = 2 * half_;
    table_.assign(static_cast<size_t>(PHASES + 1) * width_, 0.0f);
    const double i0b = bessel0(BETA);
    for (int p = 0; p <= PHASES; p++) {
        const double frac = static_cast<double>(p) / PHASES;
        double sum = 0.0;
        const int row = p * width_;
        for (int k = 0; k < width_; k++) {
            // Tap k reads input sample (i0 - half + 1 + k); its distance from the output point is t.
            const double t = (k - half_ + 1) - frac;
            const double x = t / half_;
            const double w = std::fabs(x) >= 1.0 ? 0.0 : bessel0(BETA * std::sqrt(1 - x * x)) / i0b;
            const double s = std::fabs(t) < 1e-12 ? 1.0 : std::sin(PI * c * t) / (PI * c * t);
            const double v = c * s * w;
            table_[row + k] = static_cast<float>(v);
            sum += v;
        }
        // Exactly unity gain at every phase (no ripple at DC from the phase grid).
        if (sum != 0.0)
            for (int k = 0; k < width_; k++) table_[row + k] = static_cast<float>(table_[row + k] / sum);
    }
    if (primed_ && half_ != oldHalf) {
        // The history window changed size: keep the newest samples, pad or trim the start.
        const int need = half_ + 1;
        const int i0 = kt::toInt(std::floor(pos_));
        if (i0 < need) {
            const int pad = need - i0;
            ensure(frames_ + pad);
            std::memmove(buf_.data() + static_cast<size_t>(pad) * channels_, buf_.data(),
                         sizeof(float) * static_cast<size_t>(frames_) * channels_);
            std::fill(buf_.begin(), buf_.begin() + static_cast<size_t>(pad) * channels_, 0.0f);
            frames_ += pad;
            pos_ += pad;
        }
    }
}

void Resampler::ensure(int n) {
    const size_t need = static_cast<size_t>(n) * channels_;
    if (buf_.size() < need) buf_.resize(std::max(need, buf_.size() * 2), 0.0f);
}

void Resampler::reset() {
    frames_ = 0;
    pos_ = 0.0;
    primed_ = false;
}

void Resampler::prime() {
    if (table_.empty()) build(0.95 * std::min(1.0, outRate_ / inRate_));
    ensure(half_ + 4096);
    std::fill(buf_.begin(), buf_.begin() + static_cast<size_t>(half_) * channels_, 0.0f);
    frames_ = half_;
    pos_ = half_;
    primed_ = true;
}

void Resampler::push(const float* src, int n, int from) {
    if (!primed_) prime();
    ensure(frames_ + n);
    std::memcpy(buf_.data() + static_cast<size_t>(frames_) * channels_, src + static_cast<size_t>(from) * channels_,
                sizeof(float) * static_cast<size_t>(n) * channels_);
    frames_ += n;
}

void Resampler::drain() {
    if (!primed_) return;
    ensure(frames_ + half_ + 1);
    std::fill(buf_.begin() + static_cast<size_t>(frames_) * channels_,
              buf_.begin() + static_cast<size_t>(frames_ + half_ + 1) * channels_, 0.0f);
    frames_ += half_ + 1;
}

int Resampler::available() const {
    if (!primed_) return 0;
    const int last = frames_ - half_ - 1;
    if (pos_ > last) return 0;
    return kt::toInt(std::floor((last - pos_) / step_)) + 1;
}

int Resampler::pull(float* dst, int max, int at) {
    if (!primed_) return 0;
    const int ch = channels_;
    int n = 0;
    int o = at * ch;
    const int last = frames_ - half_ - 1;
    const float* buf = buf_.data();
    const float* table = table_.data();
    const int width = width_;
    while (n < max && pos_ <= last) {
        const int i0 = kt::toInt(std::floor(pos_));
        const double f = (pos_ - i0) * PHASES;
        const int p = kt::toInt(f);
        const float t = static_cast<float>(f - p);
        const float* r0 = table + static_cast<size_t>(p) * width;
        const float* r1 = r0 + width;
        const int base = (i0 - half_ + 1) * ch;
        for (int c = 0; c < ch; c++) {
            float acc0 = 0.0f;
            float acc1 = 0.0f;
            int idx = base + c;
            for (int k = 0; k < width; k++) {
                const float x = buf[idx];
                acc0 += x * r0[k];
                acc1 += x * r1[k];
                idx += ch;
            }
            dst[o + c] = acc0 + (acc1 - acc0) * t;
        }
        o += ch;
        n++;
        pos_ += step_;
    }
    // Drop what no future output needs.
    const int keepFrom = kt::toInt(std::floor(pos_)) - half_;
    if (keepFrom > 8192) {
        std::memmove(buf_.data(), buf_.data() + static_cast<size_t>(keepFrom) * ch,
                     sizeof(float) * static_cast<size_t>(frames_ - keepFrom) * ch);
        frames_ -= keepFrom;
        pos_ -= keepFrom;
    }
    return n;
}

} // namespace sonica

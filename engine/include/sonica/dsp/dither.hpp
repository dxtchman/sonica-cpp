// Going back from floats to whole numbers: TPDF dither (rounding alone leaves distortion in quiet passages), and
// only when the sound was actually changed, so untouched samples stay bit-exact.
// Translated from shared/common/com/andy/sonica/Dsp.kt (class Dither); same random sequence as the Kotlin.
#pragma once

#include <cstdint>

#include "sonica/kt.hpp"

namespace sonica {

class Dither {
public:
    double rand() {
        uint32_t x = rng_;
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        rng_ = x;
        return static_cast<double>(x) / 4294967296.0;
    }

    /** One sample as 16-bit. */
    int16_t to16(float v, bool dither) {
        double d = 0.0;
        if (dither) {
            const double a = rand();
            const double b = rand();
            d = a + b - 1.0;
        }
        const double scaled = v * 32767.0 + d;
        return static_cast<int16_t>(kt::coerceIn(kt::roundToInt(scaled), -32768, 32767));
    }

    /** One sample as 24-bit (in an int). Untouched 16- and 24-bit sources come back exactly. */
    int32_t to24(float v, bool dither) {
        double d = 0.0;
        if (dither) {
            const double a = rand();
            const double b = rand();
            d = a + b - 1.0;
        }
        const double scaled = v * 8388608.0 + d;
        return kt::coerceIn(kt::roundToInt(scaled), -8388608, 8388607);
    }

    /** One sample as 32-bit (no dither needed: far below hearing). */
    int32_t to32(float v) {
        const double scaled = static_cast<double>(v) * 2147483648.0;
        if (scaled >= 2147483647.0) return INT32_MAX;
        if (scaled <= -2147483648.0) return INT32_MIN;
        return kt::roundToInt(scaled);
    }

private:
    uint32_t rng_ = 0x9E3779B9u;
};

} // namespace sonica

// Translated from shared/common/com/andy/sonica/Dsp.kt (object Biquad). Same expressions in the same order, so
// the coefficients come out the same as on the JVM.
#include "sonica/dsp/biquad.hpp"

#include <cmath>

#include "sonica/kt.hpp"

namespace sonica::Biquad {

using kt::PI;

void lowpass(BiquadCoef& k, double f, double sr) {
    const double w = 2.0 * PI * f / sr;
    const double alpha = std::sin(w) / (2.0 / std::sqrt(2.0));
    const double cw = std::cos(w);
    const double a0 = 1.0 + alpha;
    k[0] = (1.0 - cw) / 2.0 / a0;
    k[1] = (1.0 - cw) / a0;
    k[2] = (1.0 - cw) / 2.0 / a0;
    k[3] = -2.0 * cw / a0;
    k[4] = (1.0 - alpha) / a0;
}

void highpass(BiquadCoef& k, double f, double sr) {
    const double w = 2.0 * PI * f / sr;
    const double alpha = std::sin(w) / (2.0 / std::sqrt(2.0));
    const double cw = std::cos(w);
    const double a0 = 1.0 + alpha;
    k[0] = (1.0 + cw) / 2.0 / a0;
    k[1] = -(1.0 + cw) / a0;
    k[2] = (1.0 + cw) / 2.0 / a0;
    k[3] = -2.0 * cw / a0;
    k[4] = (1.0 - alpha) / a0;
}

void peaking(BiquadCoef& k, double f, double q, double db, double sr) {
    const double a = std::pow(10.0, db / 40.0);
    const double w = 2.0 * PI * f / sr;
    const double alpha = std::sin(w) / (2.0 * q);
    const double cw = std::cos(w);
    const double a0 = 1.0 + alpha / a;
    k[0] = (1.0 + alpha * a) / a0;
    k[1] = (-2.0 * cw) / a0;
    k[2] = (1.0 - alpha * a) / a0;
    k[3] = (-2.0 * cw) / a0;
    k[4] = (1.0 - alpha / a) / a0;
}

void shelf(BiquadCoef& k, double f, double db, double sr, bool high, double q) {
    const double a = std::pow(10.0, db / 40.0);
    const double w = 2.0 * PI * f / sr;
    const double cw = std::cos(w);
    const double alpha = std::sin(w) / (2.0 * q);
    const double sa = 2.0 * std::sqrt(a) * alpha;
    if (!high) {
        const double a0 = (a + 1.0) + (a - 1.0) * cw + sa;
        k[0] = a * ((a + 1.0) - (a - 1.0) * cw + sa) / a0;
        k[1] = 2.0 * a * ((a - 1.0) - (a + 1.0) * cw) / a0;
        k[2] = a * ((a + 1.0) - (a - 1.0) * cw - sa) / a0;
        k[3] = -2.0 * ((a - 1.0) + (a + 1.0) * cw) / a0;
        k[4] = ((a + 1.0) + (a - 1.0) * cw - sa) / a0;
    } else {
        const double a0 = (a + 1.0) - (a - 1.0) * cw + sa;
        k[0] = a * ((a + 1.0) + (a - 1.0) * cw + sa) / a0;
        k[1] = -2.0 * a * ((a - 1.0) + (a + 1.0) * cw) / a0;
        k[2] = a * ((a + 1.0) + (a - 1.0) * cw - sa) / a0;
        k[3] = 2.0 * ((a - 1.0) - (a + 1.0) * cw) / a0;
        k[4] = ((a + 1.0) - (a - 1.0) * cw - sa) / a0;
    }
}

double magDb(const BiquadCoef& k, double f, double sr) {
    const double w = 2.0 * PI * f / sr;
    const double c1 = std::cos(w), s1 = std::sin(w), c2 = std::cos(2.0 * w), s2 = std::sin(2.0 * w);
    const double nr = k[0] + k[1] * c1 + k[2] * c2;
    const double ni = -(k[1] * s1 + k[2] * s2);
    const double dr = 1.0 + k[3] * c1 + k[4] * c2;
    const double di = -(k[3] * s1 + k[4] * s2);
    return 10.0 * std::log10((nr * nr + ni * ni) / (dr * dr + di * di));
}

} // namespace sonica::Biquad

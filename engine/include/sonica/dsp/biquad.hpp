// RBJ audio EQ cookbook filters, stored as b0, b1, b2, a1, a2 (normalized by a0), and their response.
// Translated from shared/common/com/andy/sonica/Dsp.kt (object Biquad).
#pragma once

#include <array>
#include <cmath>

namespace sonica {

using BiquadCoef = std::array<double, 5>;

namespace Biquad {

void lowpass(BiquadCoef& k, double f, double sr);
void highpass(BiquadCoef& k, double f, double sr);
void peaking(BiquadCoef& k, double f, double q, double db, double sr);
/** q = 0.707 is the classic gentle shelf; AutoEQ gives its own Q per shelf. */
void shelf(BiquadCoef& k, double f, double db, double sr, bool high, double q = 1.0 / std::sqrt(2.0));
/** How much one filter lifts or cuts frequency f, in dB. */
double magDb(const BiquadCoef& k, double f, double sr);

} // namespace Biquad
} // namespace sonica

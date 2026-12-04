// Kotlin's number rules, so translated code rounds and truncates exactly the way the Kotlin original does.
// Every DSP file that was translated from Kotlin uses these instead of the C++ casts (which are undefined for
// out-of-range values and round differently).
#pragma once

#include <cmath>
#include <cstdint>
#include <limits>

namespace sonica::kt {

/** Kotlin `Double.toInt()`: toward zero, NaN is 0, saturates at the Int range. */
inline int32_t toInt(double v) {
    if (std::isnan(v)) return 0;
    if (v >= 2147483647.0) return std::numeric_limits<int32_t>::max();
    if (v <= -2147483648.0) return std::numeric_limits<int32_t>::min();
    return static_cast<int32_t>(v);
}

/** Kotlin `Float.toInt()`. */
inline int32_t toInt(float v) { return toInt(static_cast<double>(v)); }

/**
 * Kotlin `Double.roundToInt()` (Java `Math.round`): to the nearest, halves toward positive infinity, saturating.
 * Kotlin throws for NaN; here NaN is 0 (the engine never rounds NaN on purpose, and must not crash if it does).
 */
inline int32_t roundToInt(double v) {
    if (std::isnan(v)) return 0;
    if (v >= 2147483647.0) return std::numeric_limits<int32_t>::max();
    if (v <= -2147483648.0) return std::numeric_limits<int32_t>::min();
    const double f = std::floor(v);
    // v - floor(v) is exact, so 0.49999999999999994 rounds to 0 the way Java does (floor(v + 0.5) would give 1).
    return static_cast<int32_t>((v - f) >= 0.5 ? f + 1.0 : f);
}

/** Kotlin `Float.roundToInt()` (Java `Math.round(float)`), done in float like Java does. */
inline int32_t roundToInt(float v) {
    if (std::isnan(v)) return 0;
    if (v >= 2147483647.0f) return std::numeric_limits<int32_t>::max();
    if (v <= -2147483648.0f) return std::numeric_limits<int32_t>::min();
    const float f = std::floor(v);
    return static_cast<int32_t>((v - f) >= 0.5f ? static_cast<double>(f) + 1.0 : static_cast<double>(f));
}

/** Kotlin `Double.roundToLong()`. */
inline int64_t roundToLong(double v) {
    if (std::isnan(v)) return 0;
    if (v >= 9.2233720368547758e18) return std::numeric_limits<int64_t>::max();
    if (v <= -9.2233720368547758e18) return std::numeric_limits<int64_t>::min();
    const double f = std::floor(v);
    return static_cast<int64_t>((v - f) >= 0.5 ? f + 1.0 : f);
}

template <typename T>
inline T coerceIn(T v, T lo, T hi) { return v < lo ? lo : (v > hi ? hi : v); }

/** Kotlin `kotlin.math.ln(Float)`: computed in double, rounded to float. */
inline float lnf(float v) { return static_cast<float>(std::log(static_cast<double>(v))); }

constexpr double PI = 3.141592653589793;

} // namespace sonica::kt

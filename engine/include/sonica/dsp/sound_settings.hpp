// Everything the sound chain does, from the settings. The same on every platform.
// Translated from shared/common/com/andy/sonica/Dsp.kt (data class SoundSettings).
#pragma once

#include <optional>
#include <vector>

#include "sonica/autoeq.hpp"

namespace sonica {

struct SoundSettings {
    bool eqOn = false;
    std::vector<float> bands = std::vector<float>(10, 0.0f);
    std::vector<float> freqs = {31.f, 62.f, 125.f, 250.f, 500.f, 1000.f, 2000.f, 4000.f, 8000.f, 16000.f};
    std::vector<float> qs = std::vector<float>(10, 1.1f);
    float bass = 0;
    float treble = 0;
    float preamp = 0;
    /** Headphone correction (AutoEQ or an imported EQ file), already filtered for "on". */
    std::optional<AutoEqProfile> correction;
    /** Turn everything down by just enough that boosts never clip (instead of squashing the peaks). */
    bool autoHeadroom = true;
    /** Volume leveling for this song, in dB. */
    float replayGainDb = 0;
    bool mono = false;
    /** -1 = all left, 0 = centered, 1 = all right. */
    float balance = 0;
    /** 0 = mono, 1 = as recorded, 2 = extra wide. */
    float width = 1;
    /** Headphones: a little of each side blended into the other at low frequencies, like speakers in a room. */
    bool crossfeed = false;
    /** For 4-channel karaoke stems (vocals split from the music): how loud the vocals are, 0 (gone) to 1 (as recorded). */
    float vocals = 1;
    /** Bit-perfect output: nothing is changed at all. */
    bool bitPerfect = false;
};

} // namespace sonica

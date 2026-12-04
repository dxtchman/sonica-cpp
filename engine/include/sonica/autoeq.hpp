// AutoEQ headphone correction: a profile of parametric filters.
// Translated from shared/common/com/andy/sonica/AutoEqFormat.kt (the data part; file parsing comes with the
// library stage).
#pragma once

#include <string>
#include <vector>

namespace sonica {

struct AutoEqFilter {
    /** PK peaking, LSC low shelf, HSC high shelf. */
    std::string type;
    float fc = 0;
    float gain = 0;
    float q = 0.707f;
};

struct AutoEqProfile {
    std::string name;
    std::string source;
    float preamp = 0;
    std::vector<AutoEqFilter> filters;
};

namespace AutoEqFormat {
constexpr int MAX_FILTERS = 16;
}

} // namespace sonica

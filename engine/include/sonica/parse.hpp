// Reading numbers the same way on every computer. C's strtof follows the program's locale: once a desktop toolkit
// calls setlocale (GTK and Qt do), "1.5" stops at the "." in German or French. Kotlin's toFloatOrNull never
// looks at the locale, so neither does this.
#pragma once

#include <clocale>
#include <cstdlib>
#include <cstring>
#include <string>

namespace sonica {

/** strtof with "." as the decimal point whatever the locale; *end is set like strtof's, pointing into s. */
inline float strtofC(const char* s, char** end) {
    const char* point = std::localeconv()->decimal_point;
    if (!point || !*point || std::strcmp(point, ".") == 0) return std::strtof(s, end);
    // Rewrite into the locale's form ('.' becomes its decimal point), then map strtof's end back into s.
    const size_t pl = std::strlen(point);
    std::string t;
    size_t n = 0;
    for (; s[n]; n++) {
        if (s[n] == '.') {
            t.append(point, pl);
        } else if (std::strncmp(s + n, point, pl) == 0) {
            break; // the locale's own point is not a decimal point here: stop, as strtof would at a stray byte
        } else {
            t.push_back(s[n]);
        }
    }
    char* e = nullptr;
    const float v = std::strtof(t.c_str(), &e);
    if (end) {
        const size_t used = static_cast<size_t>(e - t.c_str());
        size_t ti = 0, si = 0;
        while (ti < used && si < n) {
            ti += s[si] == '.' ? pl : 1;
            si++;
        }
        *end = const_cast<char*>(s) + si;
    }
    return v;
}

} // namespace sonica

// What this engine build is: version, and which parts it was built with.
#pragma once

#include <string>

namespace sonica {

struct EngineInfo {
    std::string version;
    bool ffmpeg = false;
    std::string ffmpegVersion;
    bool output = false;
};

EngineInfo engineInfo();

} // namespace sonica

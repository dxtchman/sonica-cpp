#include "sonica/engine_info.hpp"

#ifdef SONICA_HAS_FFMPEG
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/avutil.h>
}
#endif

namespace sonica {

EngineInfo engineInfo() {
    EngineInfo i;
    i.version = "0.1.0";
#ifdef SONICA_HAS_FFMPEG
    i.ffmpeg = true;
    i.ffmpegVersion = av_version_info();
#endif
#ifdef SONICA_HAS_OUTPUT
    i.output = true;
#endif
    return i;
}

} // namespace sonica

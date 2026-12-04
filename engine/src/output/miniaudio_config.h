/* The parts of miniaudio Sonica uses, the same in every file that includes it. Only playback is needed: no
 * recording, encoding or decoding (FFmpeg decodes), no node graph or resource manager, so the engine stays small.
 * Room Tune's microphone will turn capture back on. */
#pragma once
#define MA_NO_DECODING
#define MA_NO_ENCODING
#define MA_NO_GENERATION
#define MA_NO_RESOURCE_MANAGER
#define MA_NO_NODE_GRAPH
#define MA_NO_ENGINE
#include "miniaudio.h"

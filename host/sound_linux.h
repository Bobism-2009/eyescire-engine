/* miniaudio, set up for what sfx.inl and the music use: one output device and
   the wav, mp3 and flac decoders. It finds PulseAudio (or PipeWire) or ALSA
   itself while running, so nothing is linked. */
#pragma once
#define MA_NO_ENCODING
#define MA_NO_GENERATION
#define MA_NO_ENGINE
#define MA_NO_NODE_GRAPH
#define MA_NO_RESOURCE_MANAGER
#include "../third_party/miniaudio/miniaudio.h"

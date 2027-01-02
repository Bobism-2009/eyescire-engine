/* miniaudio on Windows: only its decoders (wav, mp3, flac), for music that is
   read from the file while it plays. The sound itself goes out through XAudio2
   (sfx.inl). The same settings where it is built (sound_win.c) and used. */
#pragma once
#define MA_NO_DEVICE_IO
#define MA_NO_ENCODING
#define MA_NO_GENERATION
#define MA_NO_ENGINE
#define MA_NO_NODE_GRAPH
#define MA_NO_RESOURCE_MANAGER
#include "../third_party/miniaudio/miniaudio.h"

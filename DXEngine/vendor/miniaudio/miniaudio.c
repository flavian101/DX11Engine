/* Ours, not miniaudio's: its implementation, once, with the .ogg decoder. (miniaudio 0.11.26, github.com/mackron/miniaudio; stb_vorbis.c is the one in its extras) */
#define STB_VORBIS_HEADER_ONLY
#include "stb_vorbis.c"

#define MINIAUDIO_IMPLEMENTATION
#include "miniaudio.h"

#undef STB_VORBIS_HEADER_ONLY
#include "stb_vorbis.c"

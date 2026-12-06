#pragma once

/* Which decoders this build has (menuconfig: CardenzaHAL > Samples) and how the vendored ones are configured.
   C and C++: the decoders' own sources (third_party_*.c) include it too, so both sides agree on their structures. */

#if defined(__has_include)
#if __has_include(<sdkconfig.h>)
#include <sdkconfig.h>
#define CARDENZA_SAMPLE_SDKCONFIG 1
#endif
#endif

#ifdef CARDENZA_SAMPLE_SDKCONFIG
/* A bool option that is off is not in sdkconfig.h at all: 0 here, so that C++ can use the names too. */
#ifndef CONFIG_CARDENZA_HAL_SAMPLE_FLAC
#define CONFIG_CARDENZA_HAL_SAMPLE_FLAC 0
#endif
#ifndef CONFIG_CARDENZA_HAL_SAMPLE_MP3
#define CONFIG_CARDENZA_HAL_SAMPLE_MP3 0
#endif
#ifndef CONFIG_CARDENZA_HAL_SAMPLE_VORBIS
#define CONFIG_CARDENZA_HAL_SAMPLE_VORBIS 0
#endif
#else
/* Builds without ESP-IDF's sdkconfig.h (host tests, simulators): every decoder, unless the build says otherwise. */
#ifndef CONFIG_CARDENZA_HAL_SAMPLE_FLAC
#define CONFIG_CARDENZA_HAL_SAMPLE_FLAC 1
#endif
#ifndef CONFIG_CARDENZA_HAL_SAMPLE_MP3
#define CONFIG_CARDENZA_HAL_SAMPLE_MP3 1
#endif
#ifndef CONFIG_CARDENZA_HAL_SAMPLE_VORBIS
#define CONFIG_CARDENZA_HAL_SAMPLE_VORBIS 1
#endif
#endif

/* dr_flac: no file functions of its own (it reads through our callbacks), no wide-character paths. */
#define DR_FLAC_NO_STDIO
#define DR_FLAC_NO_WCHAR
/* dr_mp3: no file functions; its read-ahead block at minimp3's minimum (16 KB, work pool) instead of 64 KB. */
#define DR_MP3_NO_STDIO
#define DRMP3_DATA_CHUNK_SIZE 16384
/* stb_vorbis: pull mode only (no push API), floats only (our conversion makes int16). Its stdio part stays: a file is
   read through a FILE* of our own (vorbis.cpp: fopencookie over the bounce block), never fopen. */
#define STB_VORBIS_NO_PUSHDATA_API
#define STB_VORBIS_NO_INTEGER_CONVERSION
/* ...and without comments: its comment packet (cover art included) would be copied into its memory; our comments.cpp
   reads the loop comments in place instead. */
#define STB_VORBIS_NO_COMMENTS
/* ...and with 256-entry fast Huffman tables a codebook instead of 1024: an open file takes about 48 KB less of the
   work pool (113 KB instead of 160 for q4 stereo at 44.1 kHz) and decoded some 10% faster on the host (the tables stay
   in the cache); longer codes take its slower search. */
#define STB_VORBIS_FAST_HUFFMAN_LENGTH 8

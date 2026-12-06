/* stb_vorbis's implementation, as its author ships it (sample/third_party, unmodified), configured by
   sample/internal/config.h. Built without warnings (it is not ours to change), and empty when the decoder is left out
   in menuconfig (CardenzaHAL > Samples).
   ESP-IDF builds this file with -fno-expensive-optimizations (CMakeLists.txt): at -O2 the Xtensa GCC of ESP-IDF 5.3
   (13.2) stops with an internal compiler error in stb_vorbis's decode_residue (postreload loads a float constant
   straight into an FP register); -O0, -Og, -Os and -O3 build it as it is. */

#include "sample/internal/config.h"

#if CONFIG_CARDENZA_HAL_SAMPLE_VORBIS
#include "sample/third_party/stb_vorbis.c"
#endif

/* ISO C forbids an empty translation unit. */
typedef int cardenza_sample_vorbis_unused;

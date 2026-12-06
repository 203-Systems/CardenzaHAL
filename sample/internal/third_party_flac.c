/* dr_flac's implementation, as its author ships it (sample/third_party, unmodified), configured by
   sample/internal/config.h. Built without warnings (it is not ours to change), and empty when the decoder is left out
   in menuconfig (CardenzaHAL > Samples). */

#include "sample/internal/config.h"

#if CONFIG_CARDENZA_HAL_SAMPLE_FLAC
#define DR_FLAC_IMPLEMENTATION
#include "sample/third_party/dr_flac.h"
#endif

/* ISO C forbids an empty translation unit. */
typedef int cardenza_sample_flac_unused;

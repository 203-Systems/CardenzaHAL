// 203 Link (net/link.h) on the web target: no radio in a page, so Start answers false, as on a board without one.
#include "net/link.h"

namespace CardenzaHAL::Link {

bool Start(const char*) { return false; }
void Stop() {}
bool Running() { return false; }
void Tick() {}
Status GetStatus() { return {}; }
void Agree(uint32_t) {}
void Refuse(uint32_t) {}
void Leave() {}
void SetTempo(uint32_t) {}
void Play() {}
void StopPlaying() {}
double BeatAt(int64_t) { return 0; }
int64_t TimeOf(double) { return 0; }

}  // namespace CardenzaHAL::Link

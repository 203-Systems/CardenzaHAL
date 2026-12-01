#pragma once

// What volume-check shows: the codec's volume (dB and its register), where it sits in the DAC's range, the two
// marks, and the keys. Pure (no ESP-IDF): the host test draws it into PNGs.

#include <cstdint>

namespace VolumeCheck {

// The ES8156's volume register: 0.5 dB a step, 0 is -95.5 dB, kUnity (0xBF) 0 dB, the DAC's full scale.
// Above it the codec adds digital gain, which clips a full-scale signal: this test stops at kUnity.
inline constexpr int kUnity = 0xBF;
inline constexpr int kLowest = 1;
inline float RegisterDb(int value) { return (value - kUnity) * 0.5f; }

// The recommended positions (green): every 6 dB down from full scale, where the codec multiplies the samples by an
// exact power of two (x1/2, x1/4, ... x1/32768: -6.02 dB each, 12 register steps is -6.0 dB, 0.02 dB from it). A
// level there scales the signal as a shift does, with no rounding of its own; the board's volume table
// (system/settings_logic.h kVolumeRegisters) puts its anchors on them: level 1 register 35 (x1/8192), level 31
// register 95 (x1/256, where its steps become 0.5 dB), level 43 register 107 (x1/128, the default), level 127
// register 191 (x1). Every register is a clean digital step all the same: the green ones are the round numbers,
// not the only good ones.
inline bool Golden(int value) { return value >= kLowest && value <= kUnity && (kUnity - value) % 12 == 0; }
inline int GoldenShift(int value) { return (kUnity - value) / 12; }  // x 1 / 2^shift
int NextGolden(int value, int direction);  // the next green one up (1) or down (-1), value if none

struct View;

// Never loud in a rush (the user's headphones, 2026-12-01): above the ceiling (the comfortable mark, or -30 dB
// while there is none) the level rises 0.5 dB a press or repeat and no faster than every kCalmRepeatMs, FN jumps go
// no higher than the ceiling, and the codec follows every change ramped by at most kRampPerFrame registers.
inline constexpr int kQuickCeiling = kUnity - 60;  // -30 dB
inline constexpr int kCalmRepeatMs = 100;          // 0.5 dB each: at most 5 dB/s
inline constexpr int kRampPerFrame = 2;            // 1 dB per 20 ms frame: 5 dB per 100 ms
int QuickCeiling(const View& view);
// The level after ADD (1) or SUB (-1), `jump` with FN (a press only: FN never repeats). `refused`: a jump up
// above the ceiling, which moves nothing.
int NextVolume(const View& view, int direction, bool jump, bool& refused);
// A held rise at or above the ceiling repeats calmly.
bool CalmRise(const View& view, int direction);
// The codec's register a frame later on the way from `applied` to `target`.
int RampToward(int applied, int target);

struct View
{
    int volume = 0;           // the register
    int mark[2] = {-1, -1};   // 1: the quietest heard, 2: the most comfortable; -1 not marked
    bool playing = true;
    bool card = false;        // the marks go to the card
    const char* toast = nullptr;  // a moment's news instead of the keys' line
    float musicRmsDb = 0;
};

extern const char* const kHint;  // the keys' line

void Draw(uint16_t* frame, const View& view);

}  // namespace VolumeCheck

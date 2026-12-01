#pragma once

// The music volume-check plays: a loop of sawtooth voices (bass, a chord pad, a lead), A minor, about 96 BPM,
// Am F C G a bar each, 10 s. Every voice is a band-limited sawtooth (PolyBLEP) through a gentle lowpass, so it
// sounds like a synthesizer rather than a buzz. Pure (no ESP-IDF): the host test renders it to a WAV.
//
// Its level is set like the music a firmware sends the codec: Normalize() measures one whole loop and scales it
// to kTargetRmsDbfs (CardenzaSynth's output: a factory preset at -18 dBFS through its +9.5 dB output gain is
// about -8.5 dBFS), with a soft limit keeping the peaks under kCeilingDbfs.

#include <cstdint>

namespace VolumeCheck {

inline constexpr int kSampleRate = 44100;
inline constexpr int kStepFrames = 6890;               // a sixteenth: 96.0 BPM
inline constexpr int kSteps = 64;                      // four bars
inline constexpr int kLoopFrames = kStepFrames * kSteps;
inline constexpr float kTargetRmsDbfs = -10.0f;
inline constexpr float kCeilingDbfs = -1.0f;

class Music
{
public:
    // Measures one loop and sets the gain (about a quarter of a second on the board), then starts at the top.
    void Normalize();
    void Restart();
    // The next `frames` samples, mono, signed 16-bit.
    void Render(int16_t* out, int frames);

    float RmsDbfs() const { return measuredRmsDb_; }   // of a loop after the gain (Normalize)
    float PeakDbfs() const { return measuredPeakDb_; }
    int Position() const { return frame_; }           // in the loop

private:
    struct Voice
    {
        float phase = 0, increment = 0, inverse = 0;  // the sawtooth's phase 0..1, its step, 1 / step
        float level = 0;                              // the envelope
        float attack = 0, decay = 0, sustain = 0, release = 0;  // per sample
        float target = 0;                             // the note's loudness
        bool held = false;
        int stage = 0;                                // off, attack, decay (to sustain), release
        float low1 = 0, low2 = 0, cutoff = 0;        // two one-pole lowpasses
    };
    float Next();
    static float Tick(Voice& voice);
    void Step(int step);
    static void Start(Voice& voice, int note, float cents, float loudness, float attackMs, float decayMs, float sustain,
                      float releaseMs, float cutoffHz);

    Voice bass_;
    Voice pad_[6];
    Voice lead_;
    int frame_ = 0;
    int leadGate_ = 0;                                // frames until the lead's note lets go
    float gain_ = 1.0f;
    float measuredRmsDb_ = 0, measuredPeakDb_ = 0;
};

}  // namespace VolumeCheck

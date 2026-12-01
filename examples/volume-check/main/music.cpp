#include "music.h"

#include <cmath>

namespace VolumeCheck {

namespace {

constexpr float kTwoPi = 6.28318530718f;

// Am F C G: the pad's triads (voice-led, around middle C), the bass's roots.
constexpr int kChords[4][3] = {{57, 60, 64}, {53, 57, 60}, {55, 60, 64}, {55, 59, 62}};
constexpr int kRoots[4] = {45, 41, 36, 43};

// The lead, a bar each: notes (MIDI) and their lengths in sixteenths, 16 a bar.
struct Note { int8_t note; int8_t steps; };
constexpr Note kLead[4][8] = {
    {{69, 2}, {72, 2}, {76, 4}, {74, 2}, {72, 2}, {71, 2}, {72, 2}, {0, 0}},
    {{69, 4}, {65, 2}, {69, 2}, {72, 4}, {69, 4}, {0, 0}},
    {{67, 2}, {72, 2}, {76, 4}, {79, 4}, {76, 2}, {74, 2}, {0, 0}},
    {{74, 4}, {71, 2}, {67, 2}, {71, 2}, {74, 2}, {72, 2}, {71, 2}},
};

float Frequency(int note, float cents) { return 440.0f * std::pow(2.0f, (note - 69 + cents / 100.0f) / 12.0f); }

// PolyBLEP: the sawtooth's step smoothed over one sample on each side (no aliasing heard).
inline float Blep(float t, float dt, float inverse)
{
    if (t < dt)
    {
        t *= inverse;
        return t + t - t * t - 1.0f;
    }
    if (t > 1.0f - dt)
    {
        t = (t - 1.0f) * inverse;
        return t * t + t + t + 1.0f;
    }
    return 0.0f;
}

enum Stage : int { kOff = 0, kAttack, kDecay, kRelease };

}  // namespace

void Music::Start(Voice& voice, int note, float cents, float loudness, float attackMs, float decayMs, float sustain,
                  float releaseMs, float cutoffHz)
{
    voice.increment = Frequency(note, cents) / kSampleRate;
    voice.inverse = 1.0f / voice.increment;
    voice.target = loudness;
    voice.attack = loudness / (attackMs * kSampleRate / 1000.0f);
    voice.decay = std::exp(-1.0f / (decayMs * kSampleRate / 1000.0f));
    voice.sustain = sustain * loudness;
    voice.release = std::exp(-1.0f / (releaseMs * kSampleRate / 1000.0f));
    voice.cutoff = 1.0f - std::exp(-kTwoPi * cutoffHz / kSampleRate);
    voice.held = true;
    voice.stage = kAttack;
}

void Music::Restart()
{
    bass_ = Voice{};
    for (Voice& voice : pad_) voice = Voice{};
    lead_ = Voice{};
    leadGate_ = 0;
    frame_ = 0;
}

void Music::Step(int step)
{
    const int bar = step / 16;
    const int at = step % 16;
    if (at == 0)
        for (int index = 0; index < 3; ++index)
        {
            Start(pad_[index * 2], kChords[bar][index], -7.0f, 0.10f, 60.0f, 700.0f, 0.75f, 400.0f, 1500.0f);
            Start(pad_[index * 2 + 1], kChords[bar][index] + 12, 6.0f, 0.05f, 60.0f, 700.0f, 0.75f, 400.0f, 1800.0f);
        }
    if (at % 2 == 0)
        Start(bass_, kRoots[bar] + (at == 6 || at == 14 ? 12 : 0), 0.0f, 0.42f, 3.0f, 160.0f, 0.5f, 50.0f, 420.0f);
    else
        bass_.held = false;
    // The lead: a note that starts on this step.
    int position = 0;
    for (const Note& note : kLead[bar])
    {
        if (note.steps == 0) break;
        if (position == at)
        {
            Start(lead_, note.note, 0.0f, 0.26f, 8.0f, 350.0f, 0.65f, 140.0f, 2400.0f);
            leadGate_ = note.steps * kStepFrames - kStepFrames / 3;
        }
        position += note.steps;
    }
}

float Music::Tick(Voice& voice)
{
    switch (voice.stage)
    {
    case kOff: return 0.0f;
    case kAttack:
        voice.level += voice.attack;
        if (voice.level >= voice.target)
        {
            voice.level = voice.target;
            voice.stage = kDecay;
        }
        if (!voice.held) voice.stage = kRelease;
        break;
    case kDecay:
        voice.level = voice.sustain + (voice.level - voice.sustain) * voice.decay;
        if (!voice.held) voice.stage = kRelease;
        break;
    case kRelease:
        voice.level *= voice.release;
        if (voice.level < 1e-5f)
        {
            voice.level = 0.0f;
            voice.stage = kOff;
        }
        break;
    }
    voice.phase += voice.increment;
    if (voice.phase >= 1.0f) voice.phase -= 1.0f;
    const float saw = 2.0f * voice.phase - 1.0f - Blep(voice.phase, voice.increment, voice.inverse);
    voice.low1 += voice.cutoff * (saw - voice.low1);
    voice.low2 += voice.cutoff * (voice.low1 - voice.low2);
    return voice.low2 * voice.level;
}

float Music::Next()
{
    if (frame_ % kStepFrames == 0) Step(frame_ / kStepFrames);
    if (leadGate_ > 0 && --leadGate_ == 0) lead_.held = false;
    float mix = Tick(bass_) + Tick(lead_);
    for (Voice& voice : pad_) mix += Tick(voice);
    if (++frame_ == kLoopFrames) frame_ = 0;
    return mix;
}

namespace {

// Under the knee the sample passes; above it, it bends toward the ceiling and never reaches it.
inline float SoftLimit(float sample, float knee, float ceiling)
{
    const float magnitude = sample < 0 ? -sample : sample;
    if (magnitude <= knee) return sample;
    const float room = ceiling - knee;
    const float bent = knee + room * std::tanh((magnitude - knee) / room);
    return sample < 0 ? -bent : bent;
}

}  // namespace

void Music::Normalize()
{
    Restart();
    double squares = 0;
    float peak = 0;
    for (int frame = 0; frame < kLoopFrames; ++frame)
    {
        const float sample = Next();
        squares += static_cast<double>(sample) * sample;
        const float magnitude = sample < 0 ? -sample : sample;
        if (magnitude > peak) peak = magnitude;
    }
    const float rawRmsDb = 10.0f * std::log10(static_cast<float>(squares / kLoopFrames));
    gain_ = std::pow(10.0f, (kTargetRmsDbfs - rawRmsDb) / 20.0f);
    measuredRmsDb_ = kTargetRmsDbfs;
    const float ceiling = std::pow(10.0f, kCeilingDbfs / 20.0f);
    const float scaledPeak = peak * gain_;
    measuredPeakDb_ = 20.0f * std::log10(scaledPeak < ceiling ? scaledPeak : ceiling);
    Restart();
}

void Music::Render(int16_t* out, int frames)
{
    const float ceiling = std::pow(10.0f, kCeilingDbfs / 20.0f);
    const float knee = ceiling * 0.6f;
    for (int index = 0; index < frames; ++index)
    {
        const float sample = SoftLimit(Next() * gain_, knee, ceiling);
        out[index] = static_cast<int16_t>(std::lrintf(sample * 32767.0f));
    }
}

}  // namespace VolumeCheck

// audio/level.h: how loud a firmware's output should be (docs/LEVELS.md) and the meter that checks it: a sine's
// RMS and peak, the loudest 400 ms of something longer, both channels together, less than 400 ms, silence,
// clipping, and that four unrelated notes at the chord's reference make the mix's.
#include <cassert>
#include <cmath>
#include <cstdio>
#include <vector>

#include "audio/level.h"

using namespace CardenzaHAL::Audio::Level;

namespace {

constexpr double kPi = 3.14159265358979323846;

bool Near(float a, float b, float by) { return std::fabs(a - b) <= by; }

// `seconds` of a sine with this RMS in dBFS, interleaved on `channels`.
std::vector<int16_t> Sine(double hz, float rmsDb, double seconds, int channels)
{
    const double amplitude = 32768.0 * std::sqrt(2.0) * std::pow(10.0, rmsDb / 20.0);
    std::vector<int16_t> out;
    for (int i = 0; i < static_cast<int>(44100 * seconds); ++i)
        for (int c = 0; c < channels; ++c) out.push_back(static_cast<int16_t>(std::lround(amplitude * std::sin(2 * kPi * hz * i / 44100.0))));
    return out;
}

// In the audio task's blocks, which never line up with the meter's own.
Reading Measure(Meter& meter, const std::vector<int16_t>& samples, int channels)
{
    const std::size_t frames = samples.size() / channels;
    for (std::size_t at = 0; at < frames; at += 256) meter.Add(&samples[at * channels], std::min<std::size_t>(256, frames - at), channels);
    return meter.Take();
}

}  // namespace

int main()
{
    Meter meter;
    assert(meter.Take().rmsDb == kSilenceDb && meter.Take().frames == 0);

    // A sine at each reference, stereo and mono: its RMS, and its peak 3 dB above.
    for (const float db : {kPolyNoteDb, kMonoNoteDb, kMixDb})
        for (const int channels : {1, 2})
        {
            const Reading r = Measure(meter, Sine(440, db, 1.0, channels), channels);
            assert(Near(r.rmsDb, db, 0.05f) && Near(r.peakDb, db + 3.01f, 0.05f));
            assert(r.frames == 44100 && r.clipped == 0);
            assert(Judge(r, db) == Verdict::Right);
        }

    // Four unrelated notes at the chord instrument's reference are the mix's.
    {
        std::vector<int16_t> chord(44100 * 2);
        for (const double hz : {261.63, 311.13, 392.0, 466.16})
        {
            const std::vector<int16_t> note = Sine(hz, kPolyNoteDb, 1.0, 2);
            for (std::size_t i = 0; i < chord.size(); ++i) chord[i] = static_cast<int16_t>(chord[i] + note[i]);
        }
        const Reading r = Measure(meter, chord, 2);
        assert(Near(r.rmsDb, kMixDb, 0.5f) && Judge(r, kMixDb) == Verdict::Right && r.peakDb < kPeakDb);
    }

    // The loudest 400 ms of a take that is mostly quiet; the next reading starts again.
    {
        std::vector<int16_t> take = Sine(440, -40, 1.0, 2);
        const std::vector<int16_t> loud = Sine(440, -12, 0.6, 2);
        take.insert(take.end(), loud.begin(), loud.end());
        const std::vector<int16_t> tail = Sine(440, -40, 1.0, 2);
        take.insert(take.end(), tail.begin(), tail.end());
        assert(Near(Measure(meter, take, 2).rmsDb, -12, 0.1f));
        assert(Near(Measure(meter, tail, 2).rmsDb, -40, 0.1f));
    }

    // One side only: half the power of both. Less than 400 ms: all of it.
    {
        std::vector<int16_t> left = Sine(440, -12, 1.0, 2);
        for (std::size_t i = 1; i < left.size(); i += 2) left[i] = 0;
        assert(Near(Measure(meter, left, 2).rmsDb, -15.01f, 0.05f));
        assert(Near(Measure(meter, Sine(440, -18, 0.13, 2), 2).rmsDb, -18, 0.1f));
    }

    // Verdicts.
    assert(Judge(Measure(meter, Sine(440, -25, 1.0, 2), 2), kPolyNoteDb) == Verdict::TooQuiet);
    assert(Judge(Measure(meter, Sine(440, -8, 1.0, 2), 2), kMixDb) == Verdict::TooLoud);
    assert(Judge(Measure(meter, std::vector<int16_t>(44100 * 2), 2), kMixDb) == Verdict::Silent);
    {
        std::vector<int16_t> clipped = Sine(440, -12, 1.0, 2);
        clipped[500] = INT16_MAX;
        clipped[501] = INT16_MIN;
        const Reading r = Measure(meter, clipped, 2);
        assert(r.clipped == 2 && Near(r.peakDb, 0, 0.001f) && Judge(r, kMixDb) == Verdict::Clips);
    }

    // An hour of full scale does not overflow anything the reading needs (one chunk at a time is summed).
    {
        const std::vector<int16_t> full(2205 * 2, INT16_MIN);
        for (int i = 0; i < 200; ++i) meter.Add(full.data(), 2205, 2);
        assert(Near(meter.Take().rmsDb, 0, 0.001f));
    }

    assert(Near(Gain(0), 1, 1e-6f) && Near(Gain(-6.0206f), 0.5f, 1e-4f) && Near(GainTo(-18, -24.0206f), 2, 1e-3f));
    std::puts("output level: ok");
    return 0;
}

// audio/limiter.h: nothing above the ceiling whatever comes in (bursts, noise, full-scale steps, not-a-numbers), what
// is under it passes unchanged 64 frames late, one gain for both sides, the gain comes back, and the block size does
// not matter. Then what it is for: notes at their reference, more and more of them, never clip (docs/LEVELS.md).
#include <cassert>
#include <cmath>
#include <cstdio>
#include <limits>
#include <random>
#include <vector>

#include "audio/limiter.h"

using namespace CardenzaHAL::Audio;

namespace {

constexpr double kPi = 3.14159265358979323846;

std::vector<int16_t> Run(Limiter& limiter, const std::vector<float>& mix, std::size_t block)
{
    std::vector<int16_t> out(mix.size());
    const std::size_t frames = mix.size() / 2;
    for (std::size_t at = 0; at < frames; at += block) limiter.Process(&mix[at * 2], &out[at * 2], std::min(block, frames - at));
    return out;
}

int Peak(const std::vector<int16_t>& samples)
{
    int peak = 0;
    for (const int16_t s : samples) peak = std::max(peak, std::abs(static_cast<int>(s)));
    return peak;
}

std::vector<float> Notes(int count, double seconds)
{
    const double amplitude = std::sqrt(2.0) * Level::Gain(Level::kPolyNoteDb);
    std::vector<float> mix(static_cast<std::size_t>(44100 * seconds) * 2);
    for (std::size_t i = 0; i < mix.size() / 2; ++i)
    {
        double sum = 0;
        for (int n = 0; n < count; ++n) sum += amplitude * std::sin(2 * kPi * 130.81 * std::pow(2.0, n * 5 / 12.0) * i / 44100.0);
        mix[i * 2] = mix[i * 2 + 1] = static_cast<float>(sum);
    }
    return mix;
}

}  // namespace

int main()
{
    const int ceiling = static_cast<int>(std::ceil(Level::Gain(Level::kPeakDb) * 32767.0f)) + 1;

    // Under the ceiling: every sample as it was, rounded, kDelayFrames late; in blocks of any size.
    {
        const std::vector<float> note = Notes(1, 0.5);
        for (const std::size_t block : {1u, 7u, 32u, 128u, 256u, 1000u})
        {
            Limiter limiter;
            const std::vector<int16_t> out = Run(limiter, note, block);
            for (std::size_t i = 0; i < Limiter::kDelayFrames * 2; ++i) assert(out[i] == 0);
            for (std::size_t i = Limiter::kDelayFrames * 2; i < out.size(); ++i)
                assert(std::fabs(out[i] - note[i - Limiter::kDelayFrames * 2] * 32767.0f) <= 0.501f);  // the nearest sample
            assert(limiter.GainNow() == 1.0f);
        }
    }

    // Whatever comes: noise up to 12 times full scale in bursts, steps, infinities. Never above the ceiling.
    {
        std::mt19937 random(7);
        std::uniform_real_distribution<float> sample(-1, 1);
        std::vector<float> mix;
        for (int burst = 0; burst < 400; ++burst)
        {
            const float size = burst % 3 == 0 ? 0.0f : std::pow(10.0f, sample(random) * 1.08f);
            const int frames = 1 + static_cast<int>(random() % 700);
            for (int i = 0; i < frames * 2; ++i) mix.push_back(burst % 5 == 4 ? size : size * sample(random));
        }
        mix[2000] = std::numeric_limits<float>::infinity();
        mix[2001] = -std::numeric_limits<float>::infinity();
        mix[3000] = std::numeric_limits<float>::quiet_NaN();
        Limiter limiter;
        const std::vector<int16_t> out = Run(limiter, mix, 256);
        assert(Peak(out) <= ceiling && Peak(out) > ceiling - 400);
        // The same in other blocks.
        Limiter other;
        assert(Run(other, mix, 77) == out);
    }

    // One gain for both sides: a loud left turns the right down as much.
    {
        std::vector<float> mix(44100 * 2);
        for (std::size_t i = 0; i < mix.size() / 2; ++i)
        {
            mix[i * 2] = static_cast<float>(3.0 * std::sin(2 * kPi * 220 * i / 44100.0));
            mix[i * 2 + 1] = mix[i * 2] / 4;
        }
        Limiter limiter;
        const std::vector<int16_t> out = Run(limiter, mix, 256);
        for (std::size_t i = 10000; i < out.size(); i += 2) assert(std::abs(out[i] - 4 * out[i + 1]) <= 4);
        // Steady: a steady sound is turned down, not reshaped (the gain hardly moves within a wave).
        const float before = limiter.GainNow();
        assert(before < 0.31f && before > 0.28f);
        // A second of silence and it is back.
        Run(limiter, std::vector<float>(44100 * 2), 256);
        assert(limiter.GainNow() > 0.99f);
    }

    // Notes at the reference, one to ten: one is at its level whatever the instrument could play, four are about the
    // mix's, ten still do not clip and stay within the mix's range.
    for (const int notes : {1, 2, 4, 6, 10})
    {
        Limiter limiter;
        Level::Meter meter;
        const std::vector<int16_t> out = Run(limiter, Notes(notes, 2.0), 256);
        meter.Add(out.data(), out.size() / 2);
        const Level::Reading r = meter.Take();
        std::printf("%2d notes: %.1f dBFS RMS, peak %.1f, gain %.2f\n", notes, r.rmsDb, r.peakDb, limiter.GainNow());
        assert(r.clipped == 0 && r.peakDb <= Level::kPeakDb + 0.01f);
        if (notes == 1) assert(Level::Judge(r, Level::kPolyNoteDb) == Level::Verdict::Right);
        if (notes >= 4) assert(Level::Judge(r, Level::kMixDb) == Level::Verdict::Right);
    }
    std::puts("limiter: ok");
    return 0;
}

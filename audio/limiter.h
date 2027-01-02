#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

#include "level.h"  // relative to this file: hosts that include it by path find it too

// The last step of a mix: float in, 16-bit out, no peak above the ceiling (-1 dBFS) and no clipping. With it a note
// keeps the level of its own (docs/LEVELS.md) however many sound: nothing is divided by the number of voices, and
// what goes over is turned down for as long as it lasts. Pure (no ESP-IDF), no heap, about 550 bytes.
//
//   static CardenzaHAL::Audio::Limiter limiter;          // the audio task's; one for the whole output
//   limiter.Process(mix, pcm, frames);                   // mix: interleaved stereo float, 1.0 is full scale
//   i2s_channel_write(tx, pcm, frames * 4, &written, portMAX_DELAY);
//
// It looks ahead: the output is 64 frames (1.5 ms) late, and the gain is already down when a peak arrives, moving in
// a straight line over 32 frames, so a limited sound neither clicks nor distorts. Both sides get one gain: the
// stereo image stays. Under the ceiling every sample passes as it is, rounded.
namespace CardenzaHAL::Audio {

    class Limiter {
    public:
        static constexpr std::size_t kChunkFrames = 32;
        static constexpr std::size_t kDelayFrames = 2 * kChunkFrames;

        // The gain comes back with a time constant of `releaseMs` once the peaks are gone.
        explicit Limiter(float ceilingDb = Level::kPeakDb, float releaseMs = 200.0f)
            : ceiling_(Level::Gain(std::min(ceilingDb, 0.0f))),
              release_(1.0f - std::exp(-static_cast<float>(kChunkFrames) / (44.1f * std::max(releaseMs, 1.0f)))) {}

        // Any number of frames a call, interleaved stereo. A sample that is not a number counts as silence.
        void Process(const float* mix, int16_t* out, std::size_t frames)
        {
            for (std::size_t frame = 0; frame < frames; ++frame)
            {
                float* held = &held_[writing_][at_ * 2];
                const float gain = gain_ + step_ * static_cast<float>(at_ + 1);
                // What this place held two chunks ago goes out, then it takes the new frame.
                out[frame * 2] = ToSample(held[0] * gain);
                out[frame * 2 + 1] = ToSample(held[1] * gain);
                held[0] = Sound(mix[frame * 2]);
                held[1] = Sound(mix[frame * 2 + 1]);
                peak_ = std::max(peak_, std::max(std::fabs(held[0]), std::fabs(held[1])));
                if (++at_ == kChunkFrames) NextChunk();
            }
        }

        // The gain now, 1 when nothing is limited: a firmware that sits well below 1 all the time mixes too loud.
        float GainNow() const { return gain_; }

    private:
        static float Sound(float sample) { return std::isfinite(sample) ? sample : 0.0f; }
        static int16_t ToSample(float value)
        {
            // Rounded by hand: one instruction on the chip, where lrintf is a call.
            const float scaled = std::clamp(value, -1.0f, 1.0f) * 32767.0f;
            return static_cast<int16_t>(scaled < 0.0f ? scaled - 0.5f : scaled + 0.5f);
        }

        // A chunk came in whole. The one that goes out next (`allowedNext_`, its largest safe gain) moves the gain in a
        // line to one that is safe for it and for the chunk after it, which is the one that just came in.
        void NextChunk()
        {
            gain_ += step_ * kChunkFrames;
            const float allowed = peak_ > ceiling_ ? ceiling_ / peak_ : 1.0f;
            const float back = gain_ + (1.0f - gain_) * release_;
            const float target = std::min(back, std::min(allowedNext_, allowed));
            step_ = (target - gain_) / kChunkFrames;
            allowedNext_ = allowed;
            peak_ = 0.0f;
            at_ = 0;
            writing_ ^= 1;
        }

        float held_[2][kChunkFrames * 2]{};
        float ceiling_;
        float release_;
        float gain_ = 1.0f;
        float step_ = 0.0f;
        float peak_ = 0.0f;
        float allowedNext_ = 1.0f;
        std::size_t at_ = 0;
        std::size_t writing_ = 0;
    };

}  // namespace CardenzaHAL::Audio

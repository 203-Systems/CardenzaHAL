#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

// How loud a firmware's own output should be, and a meter to check it. Pure (no ESP-IDF): host tests and
// simulators use it too. The guide, with what was measured: docs/LEVELS.md.
//
// The board's volume (system/settings.h) is one setting for every firmware, so it only means the same loudness
// everywhere when the samples they write to I2S are about equally loud. The references are dBFS RMS of those
// 16-bit samples (32768 is 0 dBFS; a full-scale sine is -3), both channels together, over the loudest 400 ms.
// A note and the mix are where CardenzaSynth plays, close to what the board's default volume (-42 dB) was chosen with.
namespace CardenzaHAL::Audio::Level {

    // One held note of an instrument that plays chords (middle C, velocity 100). Four of them together are
    // about 6 dB more: kMixDb.
    inline constexpr float kPolyNoteDb = -18.0f;
    // One held note of an instrument that only ever plays one (a lead, a bass, a wind model).
    inline constexpr float kMonoNoteDb = -15.0f;
    // Everything at once: a full chord, a whole groove, a song, a game's music with its effects.
    inline constexpr float kMixDb = -12.0f;
    // Within this of its reference a sound is right.
    inline constexpr float kToleranceDb = 3.0f;

    // Peaks: a single drum hit's about here (a hit is too short for its RMS to say much) ...
    inline constexpr float kHitPeakDb = -6.0f;
    // ... and nothing ever above this: a limiter on the mix holds it, never the int16 range.
    inline constexpr float kPeakDb = -1.0f;

    // What the meter says of silence.
    inline constexpr float kSilenceDb = -96.0f;

    // A level in dB as a factor: Gain(-6) is about 0.5.
    inline float Gain(float db) { return std::pow(10.0f, db / 20.0f); }

    // The factor that takes a sound measured at `measuredDb` to `referenceDb`.
    inline float GainTo(float referenceDb, float measuredDb) { return Gain(referenceDb - measuredDb); }

    struct Reading {
        float rmsDb = kSilenceDb;   // dBFS RMS of the loudest 400 ms (of all of it while there is less)
        float peakDb = kSilenceDb;  // dBFS of the largest sample
        uint32_t frames = 0;        // frames measured
        uint32_t clipped = 0;       // samples at the int16 range's ends: a mix that clips
    };

    enum class Verdict : uint8_t { Silent, TooQuiet, Right, TooLoud, Clips };

    inline Verdict Judge(const Reading& reading, float referenceDb)
    {
        if (reading.clipped > 0) return Verdict::Clips;
        if (reading.rmsDb <= kSilenceDb) return Verdict::Silent;
        if (reading.rmsDb < referenceDb - kToleranceDb) return Verdict::TooQuiet;
        return reading.rmsDb > referenceDb + kToleranceDb ? Verdict::TooLoud : Verdict::Right;
    }

    // Measures what is written to I2S: Add() every block right before i2s_channel_write(), Take() the reading and
    // log it. For development builds (it multiplies every sample); one task uses a meter at a time. No heap.
    class Meter {
    public:
        // Interleaved 16-bit samples at 44.1 kHz: 2 channels, or 1.
        void Add(const int16_t* samples, std::size_t frames, int channels = 2)
        {
            if (samples == nullptr || channels < 1) return;
            for (std::size_t frame = 0; frame < frames; ++frame)
            {
                int64_t square = 0;
                for (int channel = 0; channel < channels; ++channel)
                {
                    const int32_t sample = *samples++;
                    square += static_cast<int64_t>(sample) * sample;
                    peak_ = std::max(peak_, sample < 0 ? -sample : sample);
                    if (sample >= INT16_MAX || sample <= INT16_MIN) ++clipped_;
                }
                sum_ += square / channels;
                ++frames_;
                if (++filled_ == kChunkFrames) CloseChunk();
            }
        }

        // The reading since the last Take() (or the start), and a new one begins.
        Reading Take()
        {
            Reading reading;
            reading.frames = frames_;
            reading.clipped = clipped_;
            double square = loudest_;
            // Less than 400 ms so far: all of it.
            if (chunks_ < kChunks && frames_ > 0)
            {
                int64_t all = sum_;
                for (std::size_t i = 0; i < chunks_; ++i) all += ring_[i];
                square = static_cast<double>(all) / frames_;
            }
            reading.rmsDb = Db(std::sqrt(square));
            reading.peakDb = Db(peak_);
            *this = Meter();
            return reading;
        }

    private:
        static constexpr uint32_t kChunkFrames = 2205;  // 50 ms
        static constexpr std::size_t kChunks = 8;       // 400 ms

        static float Db(double amplitude)
        {
            if (amplitude <= 0.0) return kSilenceDb;
            return std::max(kSilenceDb, static_cast<float>(20.0 * std::log10(amplitude / 32768.0)));
        }

        void CloseChunk()
        {
            ring_[chunks_ % kChunks] = sum_;
            ++chunks_;
            sum_ = 0;
            filled_ = 0;
            if (chunks_ < kChunks) return;
            int64_t window = 0;
            for (const int64_t chunk : ring_) window += chunk;
            loudest_ = std::max(loudest_, static_cast<double>(window) / (kChunkFrames * kChunks));
        }

        std::array<int64_t, kChunks> ring_{};
        int64_t sum_ = 0;
        double loudest_ = 0.0;
        std::size_t chunks_ = 0;
        uint32_t filled_ = 0;
        uint32_t frames_ = 0;
        uint32_t clipped_ = 0;
        int32_t peak_ = 0;
    };

}  // namespace CardenzaHAL::Audio::Level

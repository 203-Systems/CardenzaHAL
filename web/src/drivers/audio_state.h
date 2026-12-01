#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>

// The speaker path the page plays: the ES8156 codec's state and the frames its I2S input carries.
namespace cardenza_web::audio {

constexpr uint32_t kRate = 44100;

// The page's audio clock, in frames at kRate since the page started (web_main.cpp: the AudioContext
// once it runs, the performance clock before).
double ClockFrames();

// The codec (i2c_codec.cpp): the page's gain for its volume register, 0 while muted or in standby.
float CodecGain();
// The page's gain for the codec's volume register (0.5 dB a step, 191 = 0xBF the DAC's full scale). The page's
// speaker is the computer's, whose own volume is the rest: the board's default volume (level 43, register 107,
// -42 dB, comfortable on headphones: system/settings_logic.h) plays at unity, a quieter register follows the codec
// dB for dB, 0 is silent, and a louder one stays at unity (the DAC's last 42 dB, which on a computer would only
// clip). Until 2026-12-01 the page played the register's absolute gain: the old default, -10 dB, at 0.32; the new
// default would have been 0.008, all but silent.
constexpr uint8_t kPageUnityRegister = 107;
inline float PageGain(uint8_t volumeRegister)
{
    if (volumeRegister == 0) return 0.0f;
    if (volumeRegister >= kPageUnityRegister) return 1.0f;
    return std::pow(10.0f, (static_cast<float>(volumeRegister) - kPageUnityRegister) * 0.5f / 20.0f);
}
bool CodecRunning();

// Mono frames the codec turns into sound, at an absolute clock position (i2s.cpp). Gaps are silence.
void Speaker(int64_t position, const float* frames, std::size_t count);
// The page's side: the next contiguous frames (count returned, position in *position).
std::size_t TakeSpeaker(float* out, std::size_t max, double* position);

// The microphone (the page's input, or silence): fills `count` frames from an absolute position.
void Microphone(int64_t position, int16_t* frames, std::size_t count);
void PushMicrophone(double position, const float* frames, std::size_t count);
bool MicrophoneWanted();

// GPIO43 is the speaker's WS and the microphone's clock: the side that configured it last owns it.
enum class Pin43 { Speaker, Microphone, Nobody };
void ClaimPin43(Pin43 owner);
Pin43 Pin43Owner();

}  // namespace cardenza_web::audio

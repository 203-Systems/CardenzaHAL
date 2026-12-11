#pragma once

#include <cstdint>

namespace CardenzaHAL::Audio::Codec::ES8156 {

bool Init();
bool SetEnabled(bool enabled);
bool IsEnabled();

// The DAC's volume register (0x14): 0.5 dB a step, 0 is -95.5 dB, 0xBF (191) 0 dB, the DAC's full scale; above it
// the codec adds digital gain, which clips a full-scale signal (nothing in the HAL goes there). One value is kept,
// the register the codec is at (or starts at: Init and SetEnabled(true) write it): SetVolume sets it from a
// percent, SetVolumeRegister directly. Both return true while the codec is not running (kept for its start).
//   percent: linear in dB over the codec's range, RegisterForPercent: (percent * 191 + 50) / 100
bool SetVolume(uint8_t volume);
uint8_t GetVolume();  // SetVolume's percent, or the one nearest the register set
bool SetVolumeRegister(uint8_t value);
uint8_t VolumeRegister();
uint8_t RegisterForPercent(uint8_t percent);

// Removes the codec from the I2C bus, so the bus can be deleted: at System::EnterDeepSleep (Hooks'
// BeforeDeepSleep, registered when the codec binds). Init (or any later access) binds it again.
void Release();

}  // namespace CardenzaHAL::Audio::Codec::ES8156
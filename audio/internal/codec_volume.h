#pragma once

#include <cstdint>

// The output's level as the codec's volume register itself (ES8156 register 0x14: 0.5 dB a step, 0 is -95.5 dB,
// 0xBF (191) 0 dB, the DAC's full scale; a value above it is taken as 0xBF: the codec's digital gain there clips).
// Internal to the HAL: the board's volume setting applies its level's register through it (the applier Audio::Init
// registers, system/settings_appliers.h; the table in system/settings_logic.h), and examples/volume-check steps
// through the registers with it.
//
// It is the same level Audio::SetVolume sets from a percent: one value, the last set either way, which every
// write of the codec's volume uses (the codec's start and restarts, Duck coming back after a flash write).
// Kept while the codec is not running (it starts at it); false then, or if the write failed (as SetVolume).
namespace CardenzaHAL::Audio::detail {

    bool SetVolumeRegister(uint8_t value);
    // The register set last (by SetVolumeRegister or SetVolume), whether or not the codec runs.
    uint8_t VolumeRegister();

}  // namespace CardenzaHAL::Audio::detail

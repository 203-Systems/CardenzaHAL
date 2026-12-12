#pragma once

#include "system/settings.h"

// How the board's settings (system/settings.h) reach the drivers: each driver registers what it does with its
// setting and how it keeps quiet while the settings are written to the flash, at its own start. The settings
// then include no driver. For the HAL's drivers (audio: Volume, display: ScreenBrightness, keyboard:
// KeyBrightness); a firmware reads and sets the settings through system/settings.h.
//
// Fixed tables, no heap; nothing here is on a hot path (a setting changes, the flash is written).
namespace CardenzaHAL::Settings {

// Applies a setting's value (its Id's range, system/settings.h). Called on the task that changed it.
using Applier = void (*)(int value);

// The driver's applier for `id`: called whenever the value changes, and when CardenzaHAL::Init reads and
// applies the settings (system/internal/settings_hooks.h). One per id: a second registration replaces it. The
// first registration of an applier, once the settings were read, also applies the current value at once (a
// driver starting after CardenzaHAL::Init read the settings starts at them, as the codec starts at the board's
// volume). Any task.
void OnChange(Id id, Applier applier);

// Around a write to the flash, which stalls both cores' caches for as long as it lasts: `guard(true)` before
// (the speaker fades out, the key lights go dark), `guard(false)` after. Guards with a lower `order` go first
// before and last after. Once per guard however often it registers; kFlashGuards at most. Any task.
using FlashGuard = void (*)(bool writing);
inline constexpr int kFlashGuards = 4;
inline constexpr int kFlashGuardAudio = 0;     // the codec's fade (Audio)
inline constexpr int kFlashGuardKeyLights = 1; // the key lights held dark (Keyboard)
bool OnFlashWrite(FlashGuard guard, int order);

}  // namespace CardenzaHAL::Settings

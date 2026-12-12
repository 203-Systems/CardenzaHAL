#pragma once

#include <cstdint>

#include "system/settings.h"

// What the rest of the HAL needs from the system settings (system/settings.h). Internal to the HAL.
namespace CardenzaHAL::Settings::detail {

    // CardenzaHAL::Init: the values from the flash (nothing is written) and what can be set before the
    // drivers start (the codec's level, the backlight); once.
    void Load();
    // After the drivers started: everything applied (the key lights' master level among them).
    void ApplyAfterInit();
    // The system menu closed: what changed while it was open is written now.
    void MenuClosed();

    // The drivers' appliers and flash guards (system/settings_appliers.h, settings_appliers.cpp), for the
    // settings' implementations: the registered applier of `id`, if any, with `value`.
    void Apply(Id id, int value);
    // The ids (a bit each) whose values were read or set: an applier of one registered from now on gets the
    // current value at once.
    void AppliersLive(uint32_t ids);
    // Every flash guard, before a write (true) and after it (false).
    void GuardFlashWrite(bool writing);

}  // namespace CardenzaHAL::Settings::detail

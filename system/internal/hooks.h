#pragma once

#include <cstdint>

#include "hooks/hooks.h"

// What the system menu (system/menu.h) needs from the rest of the HAL. Internal to the HAL.
namespace CardenzaHAL::System::detail {

    // The side key (HOME, GPIO0) as the pad reads it, or held from a computer (InjectHome).
    bool HomeButtonRaw();
    // HOME held (true) or let go from a computer: the development channel's KEYS, through hooks/hooks.h's
    // Hooks::InjectHome.
    void InjectHome(bool down);
    // The menu has the side key (true): GetHomeButton reports it released. Then false: hidden until it is
    // let go, so the press that opened or closed the menu never reaches the firmware.
    void HoldHomeButton(bool held);

    // USB (usb/usb.cpp) sets how to leave the host before a restart when it started (hooks/hooks.h's
    // Hooks::SetUsbStop; the name here stays); StopUsb runs it once (nothing when USB never started, and nothing
    // of TinyUSB is linked for it).
    inline void SetUsbStop(void (*stop)())
    {
        Hooks::SetUsbStop(stop);
    }
    void StopUsb();

    // One of the Launcher's tickets (system/launcher.h, LauncherTicket) for the next restart.
    void WriteLauncherTicket(uint32_t value);
    // Writes it after everything that would overwrite it (ESP-IDF's timekeeping sync) and restarts.
    [[noreturn]] void RestartWithTicket(uint32_t value);

    // The side key's pad as System::Init sets it (an input with its pull-up): board/home_pin.h, which the SD
    // card's users (storage, the USB drive) call themselves after the SD driver let a 4-bit slot go.
    void RestoreHomeButton();

    // CardenzaHAL::Init, first: early crashes in a row go back to the Launcher (system/crash_loop.cpp).
    void CheckCrashLoop();

}  // namespace CardenzaHAL::System::detail

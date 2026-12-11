#pragma once

#include <cstddef>
#include <cstdint>

#include "display/region.h"
#include "hooks/hooks.h"

// The screen stream (usb/camera.h) sees every frame the firmware presents. Internal to the HAL.
namespace CardenzaHAL::Display::detail {

    // Called at every framebuffer Present* while set, with the display's lock held, in the firmware's task: the
    // frame, and the regions the firmware presented (for PresentChanged: those it found changed, and its refresh
    // band; while the system menu is open: the whole screen). Keep it short. Null: none (the present paths then
    // test this one pointer and nothing else). It is hooks/hooks.h's present tap: the names here stay.
    using PresentHook = Hooks::PresentTap;
    inline void SetPresentHook(PresentHook hook)
    {
        Hooks::SetPresentTap(hook);
    }

}  // namespace CardenzaHAL::Display::detail

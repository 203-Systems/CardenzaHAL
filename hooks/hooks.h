#pragma once

#include <cstddef>
#include <cstdint>

// The HAL's registry: what a module does at another module's moment, without either including the other.
// The module a moment belongs to emits it; the ones that care register for it at their start. Fixed arrays,
// no heap: a registration that does not fit is refused, never grown.
//
// For the HAL's own modules (and extensions built on it). A firmware has its own ways to hear of these
// moments (it calls System::EnterDeepSleep itself).
//
// Taps (below the events): one owner each, on a path that must stay cheap. The module the path belongs to
// keeps the pointer and implements the setter (the same storage and the same guarantees as before there was
// this header: a single atomic pointer, or the display's lock), so a tap's user includes only this header.

namespace CardenzaHAL::Display {
struct Region;  // display/region.h
}

namespace CardenzaHAL::Hooks {

enum class Event : uint8_t {
    // System::EnterDeepSleep, before it deletes the I2C bus (ESP-IDF deletes a bus only with no device on it):
    // the devices on the bus let go of it. The codec's (audio/codec/es8156.cpp).
    BeforeDeepSleep,
    kCount
};

using Handler = void (*)(Event event, void* context);

// Handlers an event holds.
inline constexpr std::size_t kSlots = 4;

// Adds `handler` with `context` to the event's handlers. True when it is there, also when it already was
// (once per handler and context, however often it is asked); false when the event's kSlots are taken. Any task,
// never an interrupt.
bool On(Event event, Handler handler, void* context = nullptr);

// Calls the event's handlers on the calling task, in the order they came. For the module the event belongs to.
// A handler may register more (they are called the next time).
void Emit(Event event);

// ---- Taps --------------------------------------------------------------------------------------------------
// Setting one replaces the one before; nullptr: none. Any task, never an interrupt.

// Every frame the firmware presents through the framebuffer paths (display/display.cpp: Present*): called with
// the display's lock held, in the firmware's task, with the regions presented (for PresentChanged those it found
// changed and its refresh band; while the system menu is open the whole screen). Keep it short. Setting takes the
// display's lock: once it returns, no call of the tap before is running. The screen stream's (usb/camera.cpp).
using PresentTap = void (*)(const uint16_t* framebuffer, const Display::Region* regions, std::size_t count);
void SetPresentTap(PresentTap tap);

// Whether the firmware sees space (key 56) down, decided each time it reads the keys (keyboard, updateKeyList):
// `down` the scan's (debounced, a computer's keys too), `nowMs` the time; nullptr: space as it is. One atomic
// load per read. The screenshots' (HOME + space).
using SpaceTap = bool (*)(bool down, uint32_t nowMs);
void SetSpaceTap(SpaceTap tap);

// How to leave the USB host before the system menu restarts the board (system/system.cpp runs it once, through
// System::detail::StopUsb; nothing when USB never started, and nothing of TinyUSB is linked for it). USB's.
using UsbStop = void (*)();
void SetUsbStop(UsbStop stop);

}  // namespace CardenzaHAL::Hooks

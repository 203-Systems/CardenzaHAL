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
//
// Calls (last): a module's function another module calls, declared here and defined by its owner, so the caller
// includes only this header.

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

// ---- Calls -------------------------------------------------------------------------------------------------
// A module's function another module calls, implemented by its owner.

// For a look at the firmware's screen (the screenshots, the screen stream, USB's development channel: SCREEN,
// STATUS). The display's (display/display.cpp). Any task.
// The panel has shown a frame of the firmware's.
bool DisplayReady();
// The next frame the firmware presents (Present*) is copied into `frame` (Display::WIDTH * HEIGHT, as presented);
// nullptr withdraws the request. Costs the firmware one copy, once.
void RequestFrame(uint16_t* frame);
// The requested frame has been copied (true once; then the request is over).
bool FrameTaken();
// The framebuffer the firmware last presented (null: none, or it draws through the panel's handles itself). Its
// memory is the firmware's: read it as it is now.
const uint16_t* LastFrame();
// For a firmware that draws through the panel's handles itself (esp_lcd_panel_draw_bitmap): the screen as it drew
// it, copied by the display as it drew (PSRAM, from its first draw). Null: it drew nothing that way, or there was no
// PSRAM for the copy.
const uint16_t* PanelDraws();

// Keys from a computer, on top of the scan: the firmware and the system menu see them (USB's development channel:
// KEYS, STATUS). The keyboard's (keyboard/). Any task.
// Key `number` (1..56) down (true) or up.
void InjectKey(int number, bool down);
// Every key the computer holds, let go.
void ReleaseInjectedKeys();
// The keys the computer holds now (at most `capacity`).
std::size_t InjectedKeys(uint8_t* numbers, std::size_t capacity);
// The keys down now as the scan has them (debounced, a computer's too, whatever the system menu hides from the
// firmware): at most `capacity` (16 at most), their numbers 1..56.
std::size_t KeysDown(uint8_t* numbers, std::size_t capacity);

// The side key (HOME, GPIO0) held from a computer (true) or let go, on top of the pad (KEYS). The system's
// (system/system.cpp). Any task.
void InjectHome(bool down);
// The side key down now: the pad's, or held from a computer. The system's. Any task.
bool HomeDown();

}  // namespace CardenzaHAL::Hooks

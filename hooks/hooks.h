#pragma once

#include <cstddef>
#include <cstdint>

// The HAL's registry: what a module does at another module's moment, without either including the other.
// The module a moment belongs to emits it; the ones that care register for it at their start. Fixed arrays,
// no heap: a registration that does not fit is refused, never grown.
//
// For the HAL's own modules (and extensions built on it). A firmware has its own ways to hear of these
// moments (it calls System::EnterDeepSleep itself).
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

}  // namespace CardenzaHAL::Hooks

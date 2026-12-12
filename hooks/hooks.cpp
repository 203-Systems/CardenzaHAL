#include "hooks/hooks.h"

#include <mutex>

namespace CardenzaHAL::Hooks {

namespace {

constexpr std::size_t kEvents = static_cast<std::size_t>(Event::kCount);

struct Slot {
    Handler handler = nullptr;
    void* context = nullptr;
};

Slot g_slots[kEvents][kSlots];
std::mutex g_mutex;  // registrations and the copy Emit takes; handlers run without it

}  // namespace

bool On(Event event, Handler handler, void* context)
{
    const auto index = static_cast<std::size_t>(event);
    if (handler == nullptr || index >= kEvents) return false;
    std::lock_guard<std::mutex> lock(g_mutex);
    for (Slot& slot : g_slots[index])
    {
        if (slot.handler == handler && slot.context == context) return true;
        if (slot.handler == nullptr)
        {
            slot = {handler, context};
            return true;
        }
    }
    return false;
}

void Emit(Event event)
{
    const auto index = static_cast<std::size_t>(event);
    if (index >= kEvents) return;
    Slot slots[kSlots];
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        for (std::size_t at = 0; at < kSlots; ++at) slots[at] = g_slots[index][at];
    }
    for (const Slot& slot : slots)
        if (slot.handler != nullptr) slot.handler(event, slot.context);
}

}  // namespace CardenzaHAL::Hooks

// The drivers' appliers and flash guards (system/settings_appliers.h), for every implementation of the
// settings (system/settings.cpp on the board, web/hal/settings.cpp in the browser).
#include "system/settings_appliers.h"

#include <atomic>
#include <mutex>

#include "system/internal/settings_hooks.h"

namespace CardenzaHAL::Settings {

namespace {

std::atomic<Applier> g_appliers[kCount] = {};
// A bit per id whose value the drivers have had (read by CardenzaHAL::Init, or set since): a new applier of
// such an id gets the current value at once, as the driver would have had it pushed before it registered.
std::atomic<uint32_t> g_live{0};

struct Guard {
    FlashGuard guard = nullptr;
    int order = 0;
};
Guard g_guards[kFlashGuards];
std::mutex g_guardsMutex;

}  // namespace

void OnChange(Id id, Applier applier)
{
    const int index = static_cast<int>(id);
    if (index < 0 || index >= kCount) return;
    const Applier before = g_appliers[index].exchange(applier);
    if (applier != nullptr && applier != before && ((g_live.load() >> index) & 1)) applier(Get(id));
}

bool OnFlashWrite(FlashGuard guard, int order)
{
    if (guard == nullptr) return false;
    std::lock_guard<std::mutex> lock(g_guardsMutex);
    for (Guard& slot : g_guards)
        if (slot.guard == guard) return true;
    for (Guard& slot : g_guards)
    {
        if (slot.guard != nullptr) continue;
        slot = {guard, order};
        return true;
    }
    return false;
}

namespace detail {

void Apply(Id id, int value)
{
    const int index = static_cast<int>(id);
    if (index < 0 || index >= kCount) return;
    if (const Applier applier = g_appliers[index].load()) applier(value);
}

void AppliersLive(uint32_t ids)
{
    g_live.fetch_or(ids);
}

void GuardFlashWrite(bool writing)
{
    Guard guards[kFlashGuards];
    int count = 0;
    {
        std::lock_guard<std::mutex> lock(g_guardsMutex);
        for (const Guard& slot : g_guards)
            if (slot.guard != nullptr) guards[count++] = slot;
    }
    // Before: the lowest order first; after: the lowest last (the guards nest). Equal orders in the order they
    // came. A few slots: sorted in place.
    for (int index = 1; index < count; ++index)
    {
        const Guard slot = guards[index];
        int at = index;
        for (; at > 0 && (writing ? guards[at - 1].order > slot.order : guards[at - 1].order < slot.order); --at)
            guards[at] = guards[at - 1];
        guards[at] = slot;
    }
    for (int index = 0; index < count; ++index) guards[index].guard(writing);
}

}  // namespace detail

}  // namespace CardenzaHAL::Settings

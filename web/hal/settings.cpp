// The board's settings (system/settings.h) on the web target: the same values, ranges and effects (the
// output's level, the backlight, the key lights' master level), kept for the page's
// life only: a simulator has no Launcher and no flash of the board to share them with, and no system menu.
// They reach the drivers as on the board, through what each registered (system/settings_appliers.h).
#include "system/settings.h"

#include <algorithm>
#include <mutex>

#include "system/internal/settings_hooks.h"
#include "system/settings_logic.h"

namespace CardenzaHAL::Settings {

namespace {

using detail::Index;

std::mutex g_mutex;
detail::Values g_values = detail::Defaults();
uint32_t g_set = 0;
Listener g_listener = nullptr;
void* g_listenerContext = nullptr;

void ApplyOne(Id id, int value)
{
    detail::Apply(id, value);
}

void Changed(uint32_t changed, const detail::Values& values)
{
    Listener listener;
    void* context;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        listener = g_listener;
        context = g_listenerContext;
    }
    detail::AppliersLive(changed);
    for (int i = 0; i < kCount; ++i)
        if ((changed >> i) & 1)
        {
            ApplyOne(detail::IdAt(i), values[i]);
            if (listener != nullptr) listener(detail::IdAt(i), values[i], context);
        }
}

}  // namespace

const Info& Describe(Id id)
{
    return detail::kInfo[std::clamp(Index(id), 0, kCount - 1)];
}

int Get(Id id)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_values[std::clamp(Index(id), 0, kCount - 1)];
}

int Set(Id id, int value)
{
    if (Index(id) < 0 || Index(id) >= kCount) return 0;
    uint32_t changed;
    detail::Values values;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        changed = detail::Apply(g_values, id, value);
        g_set |= 1u << Index(id);
        values = g_values;
    }
    Changed(changed, values);
    return values[Index(id)];
}

void Reset()
{
    uint32_t changed;
    detail::Values values;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        changed = detail::ApplyReset(g_values);
        values = g_values;
    }
    Changed(changed, values);
}

bool Stored(Id id)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    return (g_set >> Index(id)) & 1;
}

bool Flush()
{
    return true;
}

bool Saved()
{
    return true;
}

void SetListener(Listener listener, void* context)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    g_listener = listener;
    g_listenerContext = context;
}

namespace detail {

void Load()
{
    AppliersLive((1u << kCount) - 1);
    Apply(Id::Volume, Settings::Get(Id::Volume));
    Apply(Id::ScreenBrightness, Settings::Get(Id::ScreenBrightness));
}

void ApplyAfterInit()
{
    Load();
    Apply(Id::KeyBrightness, Settings::Get(Id::KeyBrightness));
}

void MenuClosed() {}


}  // namespace detail

}  // namespace CardenzaHAL::Settings

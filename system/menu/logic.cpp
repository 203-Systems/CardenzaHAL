// The system menu's decisions and drawing (system/menu/logic.h). Pure: built into the HAL and the host tests.
#include "system/menu/logic.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "display/backlight_brightness.h"
#include "system/menu/launcher/lcd.h"
#include "system/menu/launcher/motion.h"

namespace CardenzaHAL::SystemMenu::detail {

// ---- Keys, lists and pages ------------------------------------------------------------------------------

Key KeyAt(int x, int y)
{
    for (const auto& k : kNavigationKeys)
        if (k.x == x && k.y == y) return k.key;
    return Key::None;
}

bool Move(ListState& list, int delta, int count)
{
    const ListState before = list;
    list.selected = std::clamp(list.selected + delta, 0, count - 1);
    list.scroll = std::clamp(list.scroll, list.selected - (kVisibleRows - 1), list.selected);
    list.scroll = std::clamp(list.scroll, 0, std::max(0, count - kVisibleRows));
    return list.selected != before.selected || list.scroll != before.scroll;
}

Settings::Id RowSetting(Row row)
{
    switch (row)
    {
        case Row::VolumeLimit: return Settings::Id::VolumeLimit;
        case Row::ScreenBrightness: return Settings::Id::ScreenBrightness;
        case Row::KeyBrightness: return Settings::Id::KeyBrightness;
        case Row::Language: return Settings::Id::Language;
        case Row::WebUsbLanding: return Settings::Id::WebUsbLanding;
        case Row::ScreenshotUpload: return Settings::Id::ScreenshotUpload;
        default: return Settings::Id::Volume;
    }
}

namespace {

int Delta(Key key)
{
    return key == Key::Up ? -1 : key == Key::Down ? 1 : 0;
}

void Open(State& state, Outcome& outcome, Page page)
{
    state.page = page;
    outcome.page = true;
    outcome.changed = true;
}

// A setting changed on the page: in the menu's values and in the outcome.
void SetValue(State& state, Outcome& outcome, Settings::Id id, int value)
{
    const uint32_t changed = Settings::detail::Apply(state.values, id, value);
    if (changed == 0) return;
    outcome.set = true;
    outcome.id = id;
    outcome.value = state.values[Settings::detail::Index(id)];
    outcome.changed = true;
}

void ApplyMain(State& state, Key key, Outcome& outcome)
{
    switch (key)
    {
        case Key::Up:
        case Key::Down: outcome.changed = Move(state.main, Delta(key), kItemCount); break;
        case Key::Back: outcome.close = true; break;
        case Key::Select:
        {
            const auto item = static_cast<Item>(std::clamp(state.main.selected, 0, kItemCount - 1));
            if (item == Item::Continue) outcome.close = true;
            else if (item == Item::Settings) Open(state, outcome, Page::Settings);
            else if (item == Item::About) Open(state, outcome, Page::About);
            else
            {
                outcome.leave = true;
                outcome.item = item;
            }
            break;
        }
        case Key::None: break;
    }
}

void ApplySettings(State& state, Key key, Outcome& outcome)
{
    switch (key)
    {
        case Key::Up:
        case Key::Down: outcome.changed = Move(state.settings, Delta(key), kRowCount); break;
        case Key::Back: Open(state, outcome, Page::Main); break;
        case Key::Select:
        {
            const auto row = static_cast<Row>(std::clamp(state.settings.selected, 0, kRowCount - 1));
            if (row == Row::Reset)
            {
                state.button = 1;  // Cancel, as the Launcher's uiConfirm
                Open(state, outcome, Page::Reset);
            }
            else if (row == Row::ScreenshotUpload)
            {
                // A switch: ENTER turns it over where it is (the Launcher's toggle rows).
                const int now = state.values[Settings::detail::Index(Settings::Id::ScreenshotUpload)];
                SetValue(state, outcome, Settings::Id::ScreenshotUpload, now != 0 ? 0 : 1);
            }
            else if (row == Row::Language)
            {
                const int at = Settings::detail::LanguageIndex(state.values[Settings::detail::Index(Settings::Id::Language)]);
                state.language = ListState{};
                Move(state.language, std::max(at, 0), Settings::detail::kLanguageCount);
                Open(state, outcome, Page::Language);
            }
            else if (row == Row::WebUsbLanding)
            {
                // The list opens on the current choice.
                const int at = state.values[Settings::detail::Index(Settings::Id::WebUsbLanding)];
                state.landing = ListState{};
                Move(state.landing, std::clamp(at, 0, kLandingChoices - 1), kLandingChoices);
                Open(state, outcome, Page::Landing);
            }
            else
            {
                state.editing = RowSetting(row);
                state.original = state.values[Settings::detail::Index(state.editing)];
                Open(state, outcome, Page::Value);
            }
            break;
        }
        case Key::None: break;
    }
}

void ApplyValue(State& state, Key key, bool fast, Outcome& outcome)
{
    const int now = state.values[Settings::detail::Index(state.editing)];
    const bool volume = state.editing == Settings::Id::Volume || state.editing == Settings::Id::VolumeLimit;
    const int step = Settings::detail::kInfo[Settings::detail::Index(state.editing)].step * (fast && volume ? kVolumeFastStep : 1);
    int next = now + Delta(key) * step;
    if (state.editing == Settings::Id::Volume && next > now)
    {
        // Louder: fast only up to the default level, then a level at a time.
        constexpr int kDefault = Settings::detail::kVolumeDefaultLevel;
        next = now >= kDefault ? now + 1 : std::min(next, kDefault);
    }
    switch (key)
    {
        case Key::Up:
        case Key::Down:
            SetValue(state, outcome, state.editing, next);
            break;
        case Key::Select: Open(state, outcome, Page::Settings); break;
        case Key::Back:
            // Back cancels: the value it had when the page opened.
            if (now != state.original) SetValue(state, outcome, state.editing, state.original);
            Open(state, outcome, Page::Settings);
            break;
        case Key::None: break;
    }
}

void ApplyLanguage(State& state, Key key, Outcome& outcome)
{
    switch (key)
    {
        case Key::Up:
        case Key::Down: outcome.changed = Move(state.language, Delta(key), Settings::detail::kLanguageCount); break;
        case Key::Select:
        {
            const int at = std::clamp(state.language.selected, 0, Settings::detail::kLanguageCount - 1);
            SetValue(state, outcome, Settings::Id::Language, Settings::detail::kLanguageCodes[at]);
            Open(state, outcome, Page::Settings);
            break;
        }
        case Key::Back: Open(state, outcome, Page::Settings); break;
        case Key::None: break;
    }
}

void ApplyLanding(State& state, Key key, Outcome& outcome)
{
    switch (key)
    {
        case Key::Up:
        case Key::Down: outcome.changed = Move(state.landing, Delta(key), kLandingChoices); break;
        case Key::Select:
            SetValue(state, outcome, Settings::Id::WebUsbLanding, std::clamp(state.landing.selected, 0, kLandingChoices - 1));
            Open(state, outcome, Page::Settings);
            break;
        case Key::Back: Open(state, outcome, Page::Settings); break;
        case Key::None: break;
    }
}

void ApplyReset(State& state, Key key, Outcome& outcome)
{
    switch (key)
    {
        case Key::Up:
        case Key::Down:
        {
            const int next = std::clamp(state.button + Delta(key), 0, 1);
            outcome.changed = next != state.button;
            state.button = next;
            break;
        }
        case Key::Select:
            if (state.button == 0)
            {
                outcome.reset = true;
                (void)Settings::detail::ApplyReset(state.values);
            }
            Open(state, outcome, Page::Settings);
            break;
        case Key::Back: Open(state, outcome, Page::Settings); break;
        case Key::None: break;
    }
}

}  // namespace

Outcome Apply(State& state, Key key, bool fast)
{
    Outcome outcome;
    switch (state.page)
    {
        case Page::Main: ApplyMain(state, key, outcome); break;
        case Page::Settings: ApplySettings(state, key, outcome); break;
        case Page::Value: ApplyValue(state, key, fast, outcome); break;
        case Page::Language: ApplyLanguage(state, key, outcome); break;
        case Page::Reset: ApplyReset(state, key, outcome); break;
        case Page::Landing: ApplyLanding(state, key, outcome); break;
        case Page::About:
            if (key == Key::Select || key == Key::Back) Open(state, outcome, Page::Main);
            break;
    }
    return outcome;
}

void ValueText(Settings::Id id, int value, char* out, std::size_t size)
{
    if (size == 0) return;
    const char* unit = Settings::detail::kInfo[Settings::detail::Index(id)].unit;
    std::snprintf(out, size, "%d%s", value, unit);
}

void SizeText(uint64_t bytes, char* out, std::size_t size)
{
    constexpr uint64_t kMb = 1024ull * 1024, kGb = kMb * 1024;
    if (bytes >= kGb)
    {
        const uint64_t tenths = (bytes * 10 + kGb / 2) / kGb;  // integers: no float formatting in a firmware's libc
        std::snprintf(out, size, "%u.%u GB", static_cast<unsigned>(tenths / 10), static_cast<unsigned>(tenths % 10));
    }
    else if (bytes >= kMb)
        std::snprintf(out, size, "%u MB", static_cast<unsigned>((bytes + kMb / 2) / kMb));
    else
        std::snprintf(out, size, "%u KB", static_cast<unsigned>((bytes + 512) / 1024));
}

Key KeyRepeat::Update(Key held, uint32_t nowMs, bool calm)
{
    calm_ = calm;
    if (held != held_)
    {
        held_ = held;
        since_ = last_ = nowMs;
        return held;
    }
    if (held != Key::Up && held != Key::Down) return Key::None;
    const uint32_t heldMs = nowMs - since_;
    // Calm: the slow repeat however long it is held (as if it were never held 1.5 s).
    const bool due = calm ? heldMs >= launcher::kKeyRepeatDelayMs && nowMs - last_ >= launcher::kKeyRepeatMs
                          : launcher::uiKeyRepeatDue(heldMs, nowMs - last_);
    if (!due) return Key::None;
    last_ = nowMs;
    return held;
}

bool KeyRepeat::Fast(uint32_t nowMs) const
{
    return !calm_ && (held_ == Key::Up || held_ == Key::Down) && nowMs - since_ >= launcher::kKeyRepeatFastAfterMs;
}

bool CalmRepeat(const State& state, Key held)
{
    // Key::Down (. and /) is more.
    return state.page == Page::Value && state.editing == Settings::Id::Volume && held == Key::Down &&
           state.values[Settings::detail::Index(Settings::Id::Volume)] >= Settings::detail::kVolumeDefaultLevel;
}

int LanguageIndex(int launcherLang)
{
    switch (launcherLang)
    {
        case 1:
        case 2: return 1;  // Simplified Chinese (2 was Traditional Chinese until 2026-11)
        case 3: return 2;  // Japanese
        case 4: return 3;  // Indonesian
        case 5: return 4;  // Vietnamese
        default: return 0;
    }
}

int Bayer(int x, int y)
{
    static constexpr uint8_t kBayer[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
    return kBayer[y & 3][x & 3];
}

namespace {

// A darkened level (0 to 103 or so) to the greys a step of 32 apart, by the dither.
uint8_t DitherGrey(int level, int x, int y)
{
    const int step = level >> 5, part = (level & 31) >> 1;  // part: 0 to 15 of the way to the next grey
    return static_cast<uint8_t>(std::min(255, (step + (part > Bayer(x, y) ? 1 : 0)) << 5));
}

}  // namespace

uint8_t BackdropGrey(uint16_t firmwarePixel, int x, int y)
{
    const int r5 = firmwarePixel >> 11, g6 = (firmwarePixel >> 5) & 63, b5 = firmwarePixel & 31;
    const int r = r5 << 3 | r5 >> 2, g = g6 << 2 | g6 >> 4, b = b5 << 3 | b5 >> 2;
    const int luma = (54 * r + 183 * g + 19 * b + 128) >> 8;
    return DitherGrey(luma * 2 / 5, x, y);
}

uint8_t BackdropField(int x, int y)
{
    return DitherGrey(20, x, y);
}

bool Dissolved(int x, int y, int step)
{
    return Bayer(x, y) * kDissolveSteps < step * 16;
}

uint8_t SceneGrey(int step, uint8_t menuGrey, const uint16_t* firmwarePixel, int x, int y)
{
    if (step >= kDissolveSteps || (step > 0 && Dissolved(x, y, step))) return menuGrey;
    return firmwarePixel != nullptr ? BackdropGrey(*firmwarePixel, x, y) : BackdropField(x, y);
}

uint16_t PanelGrey(uint8_t grey)
{
    const uint16_t five = grey >> 3;
    return static_cast<uint16_t>(five << 11 | (five << 1 | five >> 4) << 5 | five);
}

bool PanelNeutral(uint16_t pixel)
{
    const int red = pixel >> 11, green = (pixel >> 5) & 63, blue = pixel & 31;
    return red == blue && green == (red << 1 | red >> 4);
}

int LauncherBrightness(bool found, int32_t stored)
{
    // Its savedBrightness (src/settings.cpp): never dark by a stored 0, never under 10.
    if (!found || stored == 0) return 100;
    return int(std::clamp<int32_t>(stored, 10, 100));
}

int LauncherBacklightDuty(int percent, int full)
{
    // Its backlightDuty (display/backlight_brightness.h, where the board's screen setting takes it too).
    return Display::detail::LauncherBacklightDuty(percent, full);
}

// ---- NVS ----------------------------------------------------------------------------------------------

namespace {

constexpr uint32_t kPageActive = 0xFFFFFFFEu;
constexpr uint32_t kPageFull = 0xFFFFFFFCu;
constexpr uint32_t kPageFreeing = 0xFFFFFFF8u;
constexpr std::size_t kEntryTable = 32;
constexpr std::size_t kFirstEntry = 64;
constexpr std::size_t kEntryBytes = 32;
constexpr int kEntries = 126;
constexpr uint8_t kEntryWritten = 2;
constexpr uint8_t kTypeU8 = 0x01;
constexpr uint8_t kTypeI32 = 0x14;

uint32_t ReadU32(const uint8_t* p)
{
    return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
}

bool Readable(const uint8_t* page)
{
    const uint32_t state = ReadU32(page);
    return state == kPageActive || state == kPageFull || state == kPageFreeing;
}

uint8_t EntryState(const uint8_t* page, int index)
{
    return (page[kEntryTable + index / 4] >> ((index % 4) * 2)) & 3;
}

bool KeyIs(const uint8_t* entry, const char* key)
{
    char stored[17] = {};
    std::memcpy(stored, entry + 8, 16);
    return std::strcmp(stored, key) == 0;
}

// Calls found(entry) for every written item that starts in this page; stops when it returns true.
template <typename Found>
bool EachItem(const uint8_t* page, Found found)
{
    if (!Readable(page)) return false;
    for (int i = 0; i < kEntries;)
    {
        if (EntryState(page, i) != kEntryWritten)
        {
            ++i;
            continue;
        }
        const uint8_t* entry = page + kFirstEntry + std::size_t(i) * kEntryBytes;
        if (found(entry)) return true;
        const int span = entry[2];
        i += span >= 1 && span <= kEntries - i ? span : 1;
    }
    return false;
}

}  // namespace

uint8_t NvsNamespaceIndex(const uint8_t* page, const char* name)
{
    uint8_t index = 0;
    EachItem(page, [&](const uint8_t* entry) {
        if (entry[0] != 0 || entry[1] != kTypeU8 || !KeyIs(entry, name)) return false;
        index = entry[24];
        return index != 0;
    });
    return index;
}

bool NvsFindI32(const uint8_t* page, uint8_t index, const char* key, int32_t& value)
{
    if (index == 0) return false;
    return EachItem(page, [&](const uint8_t* entry) {
        if (entry[0] != index || entry[1] != kTypeI32 || !KeyIs(entry, key)) return false;
        value = static_cast<int32_t>(ReadU32(entry + 24));
        return true;
    });
}

bool NvsFindU8(const uint8_t* page, uint8_t index, const char* key, uint8_t& value)
{
    if (index == 0) return false;
    return EachItem(page, [&](const uint8_t* entry) {
        if (entry[0] != index || entry[1] != kTypeU8 || !KeyIs(entry, key)) return false;
        value = entry[24];
        return true;
    });
}

}  // namespace CardenzaHAL::SystemMenu::detail

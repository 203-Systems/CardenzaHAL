// The system settings' decisions (system/settings_logic.h). Pure: built into the HAL, the web target and the
// host tests.
#include "system/settings_logic.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace CardenzaHAL::Settings::detail {

// The menu's steps: every level of the volumes (0.5 or 1 dB; held, the menu takes bigger steps: system/menu/logic.h),
// the Launcher's 5 for the backlight, every level of the key lights.
const Info kInfo[kCount] = {
    {"volume", 0, kVolumeTopLevel, 1, kVolumeDefaultLevel, ""},
    {"volume_limit", kVolumeFineLevel, kVolumeTopLevel, 1, kVolumeTopLevel, ""},
    {"screen_brightness", 10, 100, 5, 100, "%"},
    {"key_brightness", 0, 15, 1, 15, ""},
    {"language", 0, 5, 1, 0, ""},
    {"webusb_landing", 0, 2, 1, 0, ""},
    {"webusb_seen", 0, 1, 1, 0, ""},
    {"screenshot_upload", 0, 1, 1, 1, ""},
};

// The screen's brightness and the language are the Launcher's own keys (its src/settings.cpp: bright with
// lnvs::setInt, an i32; lang a u8), so the Launcher, the menu and every firmware show the same. A board
// that kept hal_system/mic_gain (until 2026-11-23 the microphone's gain was a setting) keeps it unread.
// The volumes' levels (0-127) are new keys since 2026-12-01: volume and volume_max kept 0-100 on the old curve,
// and still do (kLegacyStored).
const Stored kStored[kCount] = {
    {kNamespace, "vol_level", kTypeU8},
    {kNamespace, "vol_limit", kTypeU8},
    {kLauncherNamespace, "bright", kTypeI32},
    {kNamespace, "key_light", kTypeU8},
    {kLauncherNamespace, "lang", kTypeU8},
    {kNamespace, "usb_landing", kTypeU8},
    {kNamespace, "usb_seen", kTypeU8},
    {kNamespace, "shot_upload", kTypeU8},
};

const Stored kLegacyStored[kCount] = {
    {kNamespace, "volume", kTypeU8},
    {kNamespace, "volume_max", kTypeU8},
    {nullptr, nullptr, 0},
    {nullptr, nullptr, 0},
    {nullptr, nullptr, 0},
    {nullptr, nullptr, 0},
    {nullptr, nullptr, 0},
    {nullptr, nullptr, 0},
};

namespace {

// The old settings' ranges (HALs from 2026-11-23 to 2026-12-01 read them so: out of range is their default).
constexpr int kLegacyVolumeMax = 100;
constexpr int kLegacyLimitMin = 10;

}  // namespace

Values Defaults()
{
    Values values{};
    for (int i = 0; i < kCount; ++i) values[i] = kInfo[i].defaultValue;
    return values;
}

bool Find(const char* key, std::size_t length, Id& id)
{
    for (int i = 0; i < kCount; ++i)
        if (std::strlen(kInfo[i].key) == length && std::memcmp(kInfo[i].key, key, length) == 0)
        {
            id = IdAt(i);
            return true;
        }
    return false;
}

int LanguageFromStored(int code)
{
    if (code == 2) return 1;  // Traditional Chinese until 2026-11: the Launcher reads it as Simplified
    return LanguageIndex(code) >= 0 ? code : 0;
}

int LanguageIndex(int code)
{
    for (int i = 0; i < kLanguageCount; ++i)
        if (kLanguageCodes[i] == code) return i;
    return -1;
}

int Clamp(Id id, int value, const Values& now)
{
    const Info& info = kInfo[Index(id)];
    switch (id)
    {
        case Id::Language:
            if (value == 2) value = 1;
            return LanguageIndex(value) >= 0 ? value : now[Index(Id::Language)];
        case Id::Volume:
            return std::clamp(value, info.min, std::min(info.max, now[Index(Id::VolumeLimit)]));
        default:
            return std::clamp(value, info.min, info.max);
    }
}

uint32_t Apply(Values& values, Id id, int value)
{
    const Values before = values;
    values[Index(id)] = Clamp(id, value, values);
    if (id == Id::VolumeLimit)
        values[Index(Id::Volume)] = std::min(values[Index(Id::Volume)], values[Index(Id::VolumeLimit)]);
    uint32_t changed = 0;
    for (int i = 0; i < kCount; ++i)
        if (values[i] != before[i]) changed |= 1u << i;
    return changed;
}

uint32_t ApplyReset(Values& values)
{
    const Values before = values;
    const int language = values[Index(Id::Language)];
    values = Defaults();
    values[Index(Id::Language)] = language;
    uint32_t changed = 0;
    for (int i = 0; i < kCount; ++i)
        if (values[i] != before[i]) changed |= 1u << i;
    return changed;
}

uint8_t VolumeRegister(int level)
{
    return kVolumeRegisters[std::clamp(level, 0, kVolumeTopLevel)];
}

int VolumeHalfDb(int level)
{
    return static_cast<int>(VolumeRegister(level)) - kCodecUnityRegister;
}

}  // namespace CardenzaHAL::Settings::detail

// The public ones (system/settings.h), the same as detail's names.
namespace CardenzaHAL::Settings {

float VolumeDb(int level)
{
    return 0.5f * static_cast<float>(detail::VolumeHalfDb(level));
}

float VolumeGain(int level)
{
    if (level <= 0) return 0.0f;
    return std::pow(10.0f, VolumeDb(level) / 20.0f);
}

int LegacyVolumeFromLevel(int level)
{
    if (level <= 0) return 0;
    const float db = VolumeDb(level);
    int best = 1;
    for (int percent = 2; percent <= detail::kLegacyVolumeMax; ++percent)
        if (std::fabs(detail::LegacyVolumeDb(percent) - db) < std::fabs(detail::LegacyVolumeDb(best) - db))
            best = percent;
    return best;
}

}  // namespace CardenzaHAL::Settings

namespace CardenzaHAL::Settings::detail {

void VolumeDbText(int level, char* out, std::size_t size)
{
    if (size == 0) return;
    const int half = -VolumeHalfDb(level);
    if (half == 0) std::snprintf(out, size, "0 dB");
    else if (half % 2 == 0) std::snprintf(out, size, "-%d dB", half / 2);
    else std::snprintf(out, size, "-%d.5 dB", half / 2);
}

int VolumeLevelForDb(float db)
{
    int best = 1;
    for (int level = 2; level <= kVolumeTopLevel; ++level)
        if (std::fabs(VolumeDb(level) - db) < std::fabs(VolumeDb(best) - db)) best = level;  // the quieter on a tie
    return best;
}

float LegacyVolumeDb(int percent)
{
    percent = std::clamp(percent, 0, kLegacyVolumeMax);
    if (percent == 0) return -INFINITY;
    return -60.0f * std::pow(1.0f - static_cast<float>(percent) / 100.0f, 1.5f);
}

int VolumeLevelFromLegacy(int percent)
{
    if (percent <= 0) return 0;
    return VolumeLevelForDb(LegacyVolumeDb(percent));
}

int ToLegacy(Id id, int value)
{
    switch (id)
    {
        case Id::Volume: return LegacyVolumeFromLevel(value);
        case Id::VolumeLimit: return std::max(kLegacyLimitMin, LegacyVolumeFromLevel(value));
        default: return value;
    }
}

int FromStored(Id id, int32_t stored)
{
    const Info& info = kInfo[Index(id)];
    switch (id)
    {
        case Id::ScreenBrightness:
            // The Launcher's savedBrightness: never dark by a stored 0, never under 10.
            return stored == 0 ? 100 : std::clamp<int32_t>(stored, info.min, info.max);
        case Id::Language:
            return LanguageFromStored(static_cast<int>(stored));
        default:
            return stored >= info.min && stored <= info.max ? static_cast<int>(stored) : info.defaultValue;
    }
}

namespace {

// A legacy key's value in its old range (as the HAL of 2026-11-23 read it).
bool LegacyInRange(Id id, int32_t value)
{
    const int low = id == Id::VolumeLimit ? kLegacyLimitMin : 0;
    return value >= low && value <= kLegacyVolumeMax;
}

bool InRange(Id id, int32_t value)
{
    const Info& info = kInfo[Index(id)];
    return value >= info.min && value <= info.max;
}

}  // namespace

Loaded FromFlash(const FlashRead& read)
{
    Loaded loaded;
    loaded.values = Defaults();
    for (int i = 0; i < kCount; ++i)
    {
        const Id id = IdAt(i);
        const Raw& key = read.key[i];
        const Raw& legacy = read.legacy[i];
        const bool hasLegacy = kLegacyStored[i].key != nullptr;
        if (key.found || (hasLegacy && legacy.found)) loaded.found |= 1u << i;
        if (!hasLegacy)
        {
            if (key.found) loaded.values[i] = FromStored(id, key.value);
            continue;
        }
        const bool own = key.found && InRange(id, key.value);
        const bool old = legacy.found && LegacyInRange(id, legacy.value);
        const Info& info = kInfo[i];
        if (own && (!old || legacy.value == ToLegacy(id, key.value)))
            loaded.values[i] = static_cast<int>(key.value);
        else if (old && (key.found || id != Id::Volume))
            // An older firmware's choice since this HAL wrote the level (or the old limit): the same loudness.
            loaded.values[i] = std::clamp(VolumeLevelFromLegacy(static_cast<int>(legacy.value)), info.min, info.max);
        // The volume of a board from before the levels (the old key only) is not carried over: it starts at the
        // default, level 43 (the user, 2026-12-01: the old default 70 is -10 dB, 32 dB over comfortable on headphones).
        // Nothing is written; the first change writes the level, and from then on it is the board's own.
    }
    // A volume above the limit (an older writer, or the limit's floor of 31): the limit wins, as Set has it.
    loaded.values[Index(Id::Volume)] = std::min(loaded.values[Index(Id::Volume)], loaded.values[Index(Id::VolumeLimit)]);
    return loaded;
}

void WritePlan::Loaded(const Values& values, uint32_t found)
{
    flash_ = values;
    found_ = found;
    stored_ = found;
    changed_ = false;
}

void WritePlan::Changed(uint32_t nowMs)
{
    changed_ = true;
    changedAt_ = nowMs;
}

uint32_t WritePlan::Dirty(const Values& values) const
{
    uint32_t dirty = 0;
    for (int i = 0; i < kCount; ++i)
        if (values[i] != flash_[i]) dirty |= 1u << i;
    return dirty;
}

bool WritePlan::Due(const Values& values, uint32_t nowMs, bool menuOpen, bool flush) const
{
    if (Dirty(values) == 0) return false;
    if (flush) return true;
    if (menuOpen) return false;
    return !changed_ || nowMs - changedAt_ >= kSettleMs;
}

void WritePlan::Written(const Values& values, uint32_t written)
{
    for (int i = 0; i < kCount; ++i)
        if ((written >> i) & 1)
        {
            flash_[i] = values[i];
            found_ |= 1u << i;
            stored_ |= 1u << i;
        }
    if (Dirty(values) == 0) changed_ = false;
}

}  // namespace CardenzaHAL::Settings::detail

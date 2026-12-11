// system/settings_logic.h: the board's settings (system/settings.h). Their ranges and defaults, the volume
// limit, the volume's 128-level table and the old 0-100 curve, the values as the flash holds them (the
// Launcher's own keys for the screen and the language; the volumes' new keys beside the old ones, both ways),
// and when changes are written.
#include <cassert>
#include <cstdlib>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "display/backlight_brightness.h"
#include "system/settings_logic.h"

using namespace CardenzaHAL::Settings;
using namespace CardenzaHAL::Settings::detail;

namespace {

void TestDescribe()
{
    const char* const keys[] = {"volume", "volume_limit", "screen_brightness", "key_brightness", "language", "webusb_landing", "webusb_seen",
                                "screenshot_upload"};
    static_assert(sizeof(keys) / sizeof(keys[0]) == kCount, "a key for every setting");
    for (int i = 0; i < kCount; ++i)
    {
        assert(std::strcmp(kInfo[i].key, keys[i]) == 0);
        assert(kInfo[i].min <= kInfo[i].defaultValue && kInfo[i].defaultValue <= kInfo[i].max && kInfo[i].step > 0);
        Id id;
        assert(Find(keys[i], std::strlen(keys[i]), id) && id == IdAt(i));
    }
    Id id;
    assert(!Find("volumes", 7, id) && !Find("volume", 5, id) && !Find("", 0, id));
    const Values defaults = Defaults();
    // A board that never stored a volume: level 43, -42 dB (the most comfortable, 2026-12-01); no limit.
    assert(defaults[Index(Id::Volume)] == 43 && defaults[Index(Id::VolumeLimit)] == 127);
    assert(kInfo[Index(Id::Volume)].min == 0 && kInfo[Index(Id::Volume)].max == 127 && kInfo[Index(Id::Volume)].step == 1);
    assert(kInfo[Index(Id::VolumeLimit)].min == 31 && kInfo[Index(Id::VolumeLimit)].max == 127);
    assert(defaults[Index(Id::ScreenBrightness)] == 100 && defaults[Index(Id::KeyBrightness)] == 15);
    assert(defaults[Index(Id::Language)] == 0);
    // The WebUSB landing page: the first time only, not seen yet.
    assert(defaults[Index(Id::WebUsbLanding)] == kLandingFirstTime && defaults[Index(Id::WebUsbSeen)] == 0);
    // The microphone's gain is the firmware's (mic/gain.h), not a setting (2026-11-23).
    assert(!Find("mic_gain", 8, id));
    // The Launcher's brightness is never under 10 (its savedBrightness).
    assert(kInfo[Index(Id::ScreenBrightness)].min == 10 && kInfo[Index(Id::ScreenBrightness)].step == 5);
}

void TestClampAndLimit()
{
    Values v = Defaults();
    assert(Apply(v, Id::Volume, 150) == (1u << Index(Id::Volume)) && v[Index(Id::Volume)] == 127);
    assert(Apply(v, Id::Volume, -3) != 0 && v[Index(Id::Volume)] == 0);
    assert(Apply(v, Id::Volume, 0) == 0);  // nothing changed
    // The limit pulls the volume down with it, and the volume stays under it.
    v[Index(Id::Volume)] = 100;
    const uint32_t both = Apply(v, Id::VolumeLimit, 60);
    assert(both == ((1u << Index(Id::VolumeLimit)) | (1u << Index(Id::Volume))));
    assert(v[Index(Id::Volume)] == 60 && v[Index(Id::VolumeLimit)] == 60);
    Apply(v, Id::Volume, 90);
    assert(v[Index(Id::Volume)] == 60);
    assert(Apply(v, Id::VolumeLimit, 127) == (1u << Index(Id::VolumeLimit)) && v[Index(Id::Volume)] == 60);
    // The limit never under level 31 (-48 dB): it cannot make the board all but silent.
    Apply(v, Id::VolumeLimit, 2);
    assert(v[Index(Id::VolumeLimit)] == 31 && v[Index(Id::Volume)] == 31);
    assert(Apply(v, Id::Volume, 10) == (1u << Index(Id::Volume)) && v[Index(Id::Volume)] == 10);  // under it: any level
    // Ranges.
    Apply(v, Id::ScreenBrightness, 3);
    assert(v[Index(Id::ScreenBrightness)] == 10);
    Apply(v, Id::KeyBrightness, 99);
    assert(v[Index(Id::KeyBrightness)] == 15);
    // Languages: the Launcher's codes; 2 (Traditional Chinese until 2026-11) is 1; anything else changes nothing.
    Apply(v, Id::Language, 3);
    assert(v[Index(Id::Language)] == 3);
    Apply(v, Id::Language, 2);
    assert(v[Index(Id::Language)] == 1);
    assert(Apply(v, Id::Language, 7) == 0 && v[Index(Id::Language)] == 1);
    assert(Apply(v, Id::Language, -1) == 0);
    for (int i = 0; i < kLanguageCount; ++i) assert(LanguageIndex(kLanguageCodes[i]) == i);
    assert(LanguageIndex(2) == -1 && LanguageFromStored(2) == 1 && LanguageFromStored(9) == 0 && LanguageFromStored(5) == 5);
    // Reset: every one to its default but the language.
    const uint32_t reset = ApplyReset(v);
    assert(!(reset & (1u << Index(Id::Language))) && v[Index(Id::Language)] == 1);
    for (int i = 0; i < kCount; ++i) assert(i == Index(Id::Language) || v[i] == kInfo[i].defaultValue);
    // Screenshots go up by default (screenshot/screenshot.h); off is 0, and nothing else.
    assert(v[Index(Id::ScreenshotUpload)] == 1);
    assert(Apply(v, Id::ScreenshotUpload, 0) != 0 && v[Index(Id::ScreenshotUpload)] == 0);
    assert(Apply(v, Id::ScreenshotUpload, 7) != 0 && v[Index(Id::ScreenshotUpload)] == 1);
    assert(ApplyReset(v) == 0);
    assert(ApplyReset(v) == 0);
}

void TestVolumeTable()
{
    // The table (2026-12-01, marks by ear on the board): silent, then 1 dB a level from -78 dB to -48 dB at 31,
    // then the codec's 0.5 dB a level to 0 dB at 127. Every level is a register: nothing rounded.
    assert(VolumeRegister(0) == 0 && VolumeRegister(1) == 35 && VolumeRegister(31) == 95 && VolumeRegister(43) == 107 &&
           VolumeRegister(127) == 191);
    assert(VolumeRegister(-5) == 0 && VolumeRegister(400) == 191);  // clamped
    for (int level = 1; level <= 31; ++level) assert(VolumeRegister(level) == 35 + 2 * (level - 1));
    for (int level = 31; level <= 127; ++level) assert(VolumeRegister(level) == 95 + (level - 31));
    for (int level = 1; level <= 127; ++level)
    {
        assert(VolumeRegister(level) > VolumeRegister(level - 1));
        const float step = VolumeDb(level) - (level > 1 ? VolumeDb(level - 1) : VolumeDb(1) - 1.0f);
        assert(step == (level <= 31 ? 1.0f : 0.5f));
        assert(VolumeRegister(level) <= kCodecUnityRegister);  // never the codec's clipping digital gain
    }
    // In dB: the marks and the ends.
    assert(VolumeDb(1) == -78.0f && VolumeDb(31) == -48.0f && VolumeDb(43) == -42.0f && VolumeDb(127) == 0.0f);
    assert(VolumeDb(0) == -95.5f && VolumeGain(0) == 0.0f && VolumeGain(127) == 1.0f);
    // Public (system/settings.h) since 2026-12, for simulators and firmware; the detail names are the same ones.
    static_assert(CardenzaHAL::Settings::kVolumeDefaultLevel == 43 &&
                  &CardenzaHAL::Settings::detail::kVolumeDefaultLevel == &CardenzaHAL::Settings::kVolumeDefaultLevel);
    assert(&CardenzaHAL::Settings::detail::VolumeDb == &CardenzaHAL::Settings::VolumeDb &&
           &CardenzaHAL::Settings::detail::VolumeGain == &CardenzaHAL::Settings::VolumeGain &&
           &CardenzaHAL::Settings::detail::LegacyVolumeFromLevel == &CardenzaHAL::Settings::LegacyVolumeFromLevel);
    assert(VolumeHalfDb(43) == -84 && VolumeHalfDb(127) == 0 && VolumeHalfDb(32) == -95);
    assert(std::fabs(VolumeGain(43) - 1.0f / 128.0f) < 0.0002f);  // x 1/128 (-42.14 dB): 0.14 dB from the register's -42
    // The green anchors: an exact 1/2^n, 12 registers (6 dB) apart from full scale.
    for (int level : {1, 31, 43, 127}) assert((191 - VolumeRegister(level)) % 12 == 0);
    char text[12];
    VolumeDbText(43, text, sizeof(text));
    assert(std::strcmp(text, "-42 dB") == 0);
    VolumeDbText(44, text, sizeof(text));
    assert(std::strcmp(text, "-41.5 dB") == 0);
    VolumeDbText(127, text, sizeof(text));
    assert(std::strcmp(text, "0 dB") == 0);
    VolumeDbText(0, text, sizeof(text));
    assert(std::strcmp(text, "-95.5 dB") == 0);
    // The level for a loudness in dB: the nearest, the quieter on a tie, never silent.
    assert(VolumeLevelForDb(-42.0f) == 43 && VolumeLevelForDb(-41.75f) == 43 && VolumeLevelForDb(-41.7f) == 44);
    assert(VolumeLevelForDb(-200.0f) == 1 && VolumeLevelForDb(6.0f) == 127 && VolumeLevelForDb(-59.1f) == 20);
}

void TestLegacy()
{
    // The 0-100 curve before 2026-12-01: -60 (1 - v / 100)^1.5 dB.
    assert(std::isinf(LegacyVolumeDb(0)) && LegacyVolumeDb(0) < 0);
    assert(LegacyVolumeDb(100) == 0.0f);
    assert(std::fabs(LegacyVolumeDb(50) + 21.21f) < 0.05f);
    assert(std::fabs(LegacyVolumeDb(70) + 9.86f) < 0.05f);
    assert(std::fabs(LegacyVolumeDb(1) + 59.1f) < 0.1f);
    for (int v = 1; v < 100; ++v) assert(LegacyVolumeDb(v) < LegacyVolumeDb(v + 1));
    // Silent is silent both ways; anything else is never silent.
    assert(LegacyVolumeFromLevel(0) == 0 && VolumeLevelFromLegacy(0) == 0);
    for (int level = 1; level <= 127; ++level) assert(LegacyVolumeFromLevel(level) >= 1);
    for (int v = 1; v <= 100; ++v) assert(VolumeLevelFromLegacy(v) >= 1);
    // The old default (70, -9.86 dB) is level 107 (-10 dB), and level 107 is 70 again; the ends meet.
    assert(VolumeLevelFromLegacy(70) == 107 && LegacyVolumeFromLevel(107) == 70);
    assert(VolumeLevelFromLegacy(100) == 127 && LegacyVolumeFromLevel(127) == 100);
    assert(VolumeLevelFromLegacy(1) == 20);  // -59.1 dB: the old curve's quietest
    // Under the old curve's quietest (-59.1 dB) the nearest old value is 1.
    for (int level = 1; level <= 19; ++level) assert(LegacyVolumeFromLevel(level) == 1);
    // Each the nearest by dB: an old value lands on a level within half the level's step (0.5 or 0.25 dB), and a
    // level on an old value within half the old curve's step there.
    for (int v = 1; v <= 100; ++v)
    {
        const int level = VolumeLevelFromLegacy(v);
        assert(std::fabs(VolumeDb(level) - LegacyVolumeDb(v)) <= (level <= 31 ? 0.5f : 0.25f) + 1e-4f);
        for (int other = 1; other <= 127; ++other)
            assert(std::fabs(VolumeDb(other) - LegacyVolumeDb(v)) + 1e-6f >= std::fabs(VolumeDb(level) - LegacyVolumeDb(v)));
    }
    for (int level = 20; level <= 127; ++level)
    {
        const int v = LegacyVolumeFromLevel(level);
        for (int other = 1; other <= 100; ++other)
            assert(std::fabs(LegacyVolumeDb(other) - VolumeDb(level)) + 1e-6f >= std::fabs(LegacyVolumeDb(v) - VolumeDb(level)));
    }
    // Both ways rise with the level.
    for (int level = 1; level < 127; ++level) assert(LegacyVolumeFromLevel(level) <= LegacyVolumeFromLevel(level + 1));
    for (int v = 1; v < 100; ++v) assert(VolumeLevelFromLegacy(v) <= VolumeLevelFromLegacy(v + 1));
    // What is written beside the new keys: the volume's old value, the limit's in its old range (10-100).
    assert(ToLegacy(Id::Volume, 43) == LegacyVolumeFromLevel(43) && ToLegacy(Id::Volume, 0) == 0);
    assert(ToLegacy(Id::VolumeLimit, 127) == 100 && ToLegacy(Id::VolumeLimit, 31) >= 10);
    for (int level = 31; level <= 127; ++level) assert(ToLegacy(Id::VolumeLimit, level) >= 10 && ToLegacy(Id::VolumeLimit, level) <= 100);
    // A volume under its limit stays under it in the old values too (an older HAL clamps the volume to volume_max).
    for (int limit = 31; limit <= 127; ++limit)
        for (int volume = 0; volume <= limit; ++volume) assert(ToLegacy(Id::Volume, volume) <= ToLegacy(Id::VolumeLimit, limit));
}

void TestBacklight()
{
    // The Launcher's duty curve (display/backlight_brightness.h): 20 % of the time at 10, always on at 100.
    using CardenzaHAL::Display::detail::LauncherBacklightDuty;
    // (Rounded here: the HAL's 12 bits; the Launcher's 10 truncate, 203.)
    assert(std::abs(LauncherBacklightDuty(10, 1023) - 203) <= 1 && LauncherBacklightDuty(100, 1023) == 1023 &&
           LauncherBacklightDuty(0, 1023) == 0);
    assert(LauncherBacklightDuty(100, 4095) == 4095);
    for (int p = 10; p < 100; ++p) assert(LauncherBacklightDuty(p, 4095) < LauncherBacklightDuty(p + 1, 4095));
}

void TestStored()
{
    // The screen's brightness and the language are the Launcher's own keys; the rest are the HAL's.
    assert(std::strcmp(kStored[Index(Id::ScreenBrightness)].nameSpace, "launcher") == 0 &&
           std::strcmp(kStored[Index(Id::ScreenBrightness)].key, "bright") == 0 &&
           kStored[Index(Id::ScreenBrightness)].type == kTypeI32);
    assert(std::strcmp(kStored[Index(Id::Language)].nameSpace, "launcher") == 0 &&
           std::strcmp(kStored[Index(Id::Language)].key, "lang") == 0 && kStored[Index(Id::Language)].type == kTypeU8);
    for (Id id : {Id::Volume, Id::VolumeLimit, Id::KeyBrightness, Id::ScreenshotUpload})
    {
        assert(std::strcmp(kStored[Index(id)].nameSpace, "hal_system") == 0);
        assert(std::strlen(kStored[Index(id)].key) <= 15);
    }
    assert(std::strlen(kNamespace) <= 15);
    // The volumes' levels are new keys (a new meaning takes a new key); the old ones stay the volumes' legacy keys.
    assert(std::strcmp(kStored[Index(Id::Volume)].key, "vol_level") == 0 && kStored[Index(Id::Volume)].type == kTypeU8);
    assert(std::strcmp(kStored[Index(Id::VolumeLimit)].key, "vol_limit") == 0 && kStored[Index(Id::VolumeLimit)].type == kTypeU8);
    assert(std::strcmp(kLegacyStored[Index(Id::Volume)].nameSpace, "hal_system") == 0 &&
           std::strcmp(kLegacyStored[Index(Id::Volume)].key, "volume") == 0 && kLegacyStored[Index(Id::Volume)].type == kTypeU8);
    assert(std::strcmp(kLegacyStored[Index(Id::VolumeLimit)].key, "volume_max") == 0);
    for (int i = 0; i < kCount; ++i)
    {
        const bool volume = i == Index(Id::Volume) || i == Index(Id::VolumeLimit);
        assert((kLegacyStored[i].key != nullptr) == volume);
        // No key is another's (new or legacy).
        for (int j = 0; j < kCount; ++j)
        {
            if (i != j && std::strcmp(kStored[i].nameSpace, kStored[j].nameSpace) == 0) assert(std::strcmp(kStored[i].key, kStored[j].key) != 0);
            if (kLegacyStored[j].key != nullptr && std::strcmp(kStored[i].nameSpace, kLegacyStored[j].nameSpace) == 0)
                assert(std::strcmp(kStored[i].key, kLegacyStored[j].key) != 0);
        }
    }
    // Read as the Launcher reads its own: brightness 0 is 100, never under 10.
    assert(FromStored(Id::ScreenBrightness, 0) == 100 && FromStored(Id::ScreenBrightness, 3) == 10 &&
           FromStored(Id::ScreenBrightness, 400) == 100 && FromStored(Id::ScreenBrightness, 55) == 55);
    assert(FromStored(Id::Language, 2) == 1 && FromStored(Id::Language, 77) == 0);
    // Anything else out of its range: the default.
    assert(FromStored(Id::Volume, 130) == 43 && FromStored(Id::Volume, 30) == 30);
    assert(FromStored(Id::KeyBrightness, 16) == 15 && FromStored(Id::KeyBrightness, 4) == 4);
}

// The flash as the start reads it: the volumes' levels, an older firmware's 0-100 both ways, nothing written.
FlashRead Flash(int level, int legacy, int limit = -1, int legacyLimit = -1)
{
    FlashRead read;
    if (level >= 0) read.key[Index(Id::Volume)] = {true, level};
    if (legacy >= 0) read.legacy[Index(Id::Volume)] = {true, legacy};
    if (limit >= 0) read.key[Index(Id::VolumeLimit)] = {true, limit};
    if (legacyLimit >= 0) read.legacy[Index(Id::VolumeLimit)] = {true, legacyLimit};
    return read;
}

void TestFromFlash()
{
    const uint32_t volumeBit = 1u << Index(Id::Volume), limitBit = 1u << Index(Id::VolumeLimit);
    // Neither key: level 43 (-42 dB), no limit, nothing stored.
    Loaded loaded = FromFlash(Flash(-1, -1));
    assert(loaded.values == Defaults() && loaded.found == 0);
    assert(loaded.values[Index(Id::Volume)] == 43 && loaded.values[Index(Id::VolumeLimit)] == 127);
    // A board from before the levels (the old keys only): the volume starts at the default, level 43, whatever the
    // old key holds (the user, 2026-12-01: the old default 70 is -10 dB, far too loud on headphones).
    loaded = FromFlash(Flash(-1, 70));
    assert(loaded.values[Index(Id::Volume)] == 43 && loaded.found == volumeBit);
    for (int v = 0; v <= 100; ++v) assert(FromFlash(Flash(-1, v)).values[Index(Id::Volume)] == 43);
    // The old limit, the same way, never under 31: an old 10 (-51 dB) is 31, and the volume under it.
    loaded = FromFlash(Flash(-1, 50, -1, 10));
    assert(loaded.values[Index(Id::VolumeLimit)] == 31 && loaded.values[Index(Id::Volume)] == 31 && loaded.found == (volumeBit | limitBit));
    assert(FromFlash(Flash(-1, -1, -1, 100)).values[Index(Id::VolumeLimit)] == 127);
    // Written by this HAL (each level with its old value beside it): the level, every one of them.
    for (int level = 0; level <= 127; ++level)
    {
        assert(FromFlash(Flash(level, ToLegacy(Id::Volume, level))).values[Index(Id::Volume)] == level);
        assert(FromFlash(Flash(level, -1)).values[Index(Id::Volume)] == level);  // (no old key: the level too)
    }
    for (int limit = 31; limit <= 127; ++limit)
        assert(FromFlash(Flash(31, ToLegacy(Id::Volume, 31), limit, ToLegacy(Id::VolumeLimit, limit))).values[Index(Id::VolumeLimit)] == limit);
    // Then an older firmware changed the old key: its choice, at the same loudness.
    loaded = FromFlash(Flash(43, 70));
    assert(loaded.values[Index(Id::Volume)] == 107);
    loaded = FromFlash(Flash(107, 69));  // 69: -10.36 dB
    assert(loaded.values[Index(Id::Volume)] == VolumeLevelFromLegacy(69) && loaded.values[Index(Id::Volume)] == 106);
    loaded = FromFlash(Flash(107, 0));  // muted there
    assert(loaded.values[Index(Id::Volume)] == 0);
    // An older firmware lowered the limit (it lowers its volume with it): both taken, the volume under the limit.
    loaded = FromFlash(Flash(100, ToLegacy(Id::Volume, 100), 127, 50));
    assert(loaded.values[Index(Id::VolumeLimit)] == VolumeLevelFromLegacy(50) &&
           loaded.values[Index(Id::Volume)] == VolumeLevelFromLegacy(50));
    // A key out of its range is not a value: the other one, or the default.
    assert(FromFlash(Flash(200, 70)).values[Index(Id::Volume)] == 107);
    assert(FromFlash(Flash(60, 150)).values[Index(Id::Volume)] == 60);
    assert(FromFlash(Flash(200, 150)).values[Index(Id::Volume)] == 43);
    assert(FromFlash(Flash(200, -1)).found == volumeBit);  // there, though unread: stored
    assert(FromFlash(Flash(-1, -1, 20, 5)).values[Index(Id::VolumeLimit)] == 127);
    // A volume above the limit read from the flash: the limit wins, as Set has it.
    loaded = FromFlash(Flash(120, ToLegacy(Id::Volume, 120), 90, ToLegacy(Id::VolumeLimit, 90)));
    assert(loaded.values[Index(Id::Volume)] == 90);
    // The same flash gives the same values at every start (reading writes nothing; a migration is read again).
    const FlashRead migrated = Flash(43, 70, 127, 100);
    assert(FromFlash(migrated).values == FromFlash(migrated).values);
    // The other settings: their one key, as before.
    FlashRead other;
    other.key[Index(Id::KeyBrightness)] = {true, 4};
    other.key[Index(Id::ScreenBrightness)] = {true, 0};
    other.key[Index(Id::Language)] = {true, 2};
    loaded = FromFlash(other);
    assert(loaded.values[Index(Id::KeyBrightness)] == 4 && loaded.values[Index(Id::ScreenBrightness)] == 100 &&
           loaded.values[Index(Id::Language)] == 1);
    assert(loaded.found == ((1u << Index(Id::KeyBrightness)) | (1u << Index(Id::ScreenBrightness)) | (1u << Index(Id::Language))));
}

// Round trips through the flash: what this HAL writes (both keys) reads back as the same level; what an older HAL
// then reads (the old keys alone) is the same loudness; and the WritePlan writes nothing at a start.
void TestRoundTrips()
{
    for (int limit = 31; limit <= 127; limit += 8)
        for (int volume = 0; volume <= 127; ++volume)
        {
            Values v = Defaults();
            Apply(v, Id::VolumeLimit, limit);
            Apply(v, Id::Volume, volume);
            // Written by this HAL.
            const FlashRead written = Flash(v[Index(Id::Volume)], ToLegacy(Id::Volume, v[Index(Id::Volume)]), v[Index(Id::VolumeLimit)],
                                            ToLegacy(Id::VolumeLimit, v[Index(Id::VolumeLimit)]));
            const Loaded back = FromFlash(written);
            assert(back.values[Index(Id::Volume)] == v[Index(Id::Volume)] && back.values[Index(Id::VolumeLimit)] == v[Index(Id::VolumeLimit)]);
            // Nothing to write after that start.
            WritePlan plan;
            plan.Loaded(back.values, back.found);
            assert(plan.Dirty(back.values) == 0);
            // An older HAL reads the old keys: within the old curve's reach of the same loudness (its quietest is
            // -59.1 dB), and its own volume_max clamp changes nothing.
            const int old = ToLegacy(Id::Volume, v[Index(Id::Volume)]);
            assert(old <= ToLegacy(Id::VolumeLimit, v[Index(Id::VolumeLimit)]));
            if (v[Index(Id::Volume)] >= 20) assert(std::fabs(LegacyVolumeDb(old) - VolumeDb(v[Index(Id::Volume)])) <= 0.5f);
            else if (v[Index(Id::Volume)] > 0) assert(old == 1);
            else assert(old == 0);
        }
}

void TestWritePlan()
{
    WritePlan plan;
    Values flash = Defaults();
    flash[Index(Id::Volume)] = 40;
    plan.Loaded(flash, 1u << Index(Id::Volume));
    assert(plan.Stored(Id::Volume) && !plan.Stored(Id::VolumeLimit));
    Values v = flash;
    assert(plan.Dirty(v) == 0 && !plan.Due(v, 0, false, true));  // nothing to write, even when asked
    // A change: written once it has rested a second, never while the menu is open, at once when asked.
    v[Index(Id::Volume)] = 50;
    plan.Changed(1000);
    assert(plan.Dirty(v) == (1u << Index(Id::Volume)));
    assert(!plan.Due(v, 1000 + kSettleMs - 1, false, false));
    assert(plan.Due(v, 1000 + kSettleMs, false, false));
    assert(!plan.Due(v, 5000, true, false));
    assert(plan.Due(v, 1001, true, true));
    // Another change starts the wait again.
    v[Index(Id::Volume)] = 52;
    plan.Changed(1900);
    assert(!plan.Due(v, 2500, false, false) && plan.Due(v, 2900, false, false));
    // Back to what the flash holds: nothing to write.
    v[Index(Id::Volume)] = 40;
    assert(plan.Dirty(v) == 0 && !plan.Due(v, 9000, false, true));
    // Written: only what was written is the flash's now.
    v[Index(Id::Volume)] = 60;
    v[Index(Id::VolumeLimit)] = 80;
    plan.Changed(10000);
    plan.Written(v, 1u << Index(Id::Volume));
    assert(plan.Dirty(v) == (1u << Index(Id::VolumeLimit)) && plan.Stored(Id::VolumeLimit) == false);
    plan.Written(v, 1u << Index(Id::VolumeLimit));
    assert(plan.Dirty(v) == 0 && plan.Stored(Id::VolumeLimit));
    // Time wraps (a uint32_t of milliseconds).
    v[Index(Id::KeyBrightness)] = 3;
    plan.Changed(0xFFFFFF00u);
    assert(!plan.Due(v, 0xFFFFFF00u + 10, false, false) && plan.Due(v, 0xFFFFFF00u + kSettleMs, false, false));
    plan.MarkSet(Id::Language);
    assert(plan.Stored(Id::Language));
}

}  // namespace

int main()
{
    TestDescribe();
    TestClampAndLimit();
    TestVolumeTable();
    TestLegacy();
    TestBacklight();
    TestStored();
    TestFromFlash();
    TestRoundTrips();
    TestWritePlan();
    std::puts("settings: ok");
    return 0;
}

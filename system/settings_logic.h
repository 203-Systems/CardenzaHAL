#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "system/settings.h"

// The system settings' decisions (system/settings.h), pure: no ESP-IDF, so the host tests check them
// (tests/settings_test.cpp). system/settings.cpp runs them on the device, web/hal/settings.cpp in a browser.
namespace CardenzaHAL::Settings::detail {

    using Values = std::array<int, kCount>;

    inline constexpr int Index(Id id) { return static_cast<int>(id); }
    inline constexpr Id IdAt(int index) { return static_cast<Id>(index); }

    // kInfo[i] describes Id i.
    extern const Info kInfo[kCount];
    Values Defaults();
    // The id named `key` (Info::key); false if none is.
    bool Find(const char* key, std::size_t length, Id& id);

    // ---- Languages: the 203 Launcher's (its NVS value launcher/lang; docs/SHARED_SETTINGS.md there) -----
    inline constexpr int kLanguageCount = 5;
    // In the Launcher's order of the picker: English, Simplified Chinese, Japanese, Indonesian, Vietnamese.
    inline constexpr uint8_t kLanguageCodes[kLanguageCount] = {0, 1, 3, 4, 5};
    inline constexpr const char* kLanguageTags[kLanguageCount] = {"en", "zh-Hans", "ja", "id", "vi"};
    // A stored code as the Launcher reads it: 2 (Traditional Chinese until 2026-11) is 1, anything unknown 0.
    int LanguageFromStored(int code);
    // The code's place in kLanguageCodes; -1 for a code that is none (2 included: Set maps it first).
    int LanguageIndex(int code);

    // ---- Values ------------------------------------------------------------------------------------------
    // `value` for `id` as Set takes it, given the others in `now`: in its range; Volume under VolumeLimit;
    // a Language that is none keeps the one in `now`.
    int Clamp(Id id, int value, const Values& now);
    // Sets `id` in `values` (Clamp), and VolumeLimit pulls Volume down with it. Returns a bit per id that
    // changed (1 << Index).
    uint32_t Apply(Values& values, Id id, int value);
    // Every id to its default but Language; the ids that changed.
    uint32_t ApplyReset(Values& values);

    // ---- The output volume: 128 levels (docs/SETTINGS.md "The volume table") --------------------------------
    //
    // The board's volume (Id::Volume) is a level, 0 to 127, and every level is one value of the codec's volume
    // register (ES8156 register 0x14: 0.5 dB a step, 0 is -95.5 dB, 191 = 0xBF is 0 dB, the DAC's full scale).
    // The table below is that register for each level, written out: no curve is computed and nothing is rounded,
    // so a level is the same sound in every firmware, in the web target and in the docs.
    //
    // Where it comes from (the user, 2026-12-01: "确保我们可以做到128级音量的表是非常好的映射 … 1点是听觉最小 …
    // 2是 … 我觉得最舒服的音量。最大音量就保持DAC所输出的最大音量范围就好"): marks set by ear on the board, on the
    // user's headphones, with examples/volume-check (sawtooth music normalised to -10 dBFS RMS, peaks at -1 dBFS:
    // about what CardenzaSynth's output carries), stepping the register 0.5 dB at a time:
    //   mark 1, the quietest still heard:  register 35   -78 dB   (x 1/8192)
    //   mark 2, the most comfortable:      register 107  -42 dB   (x 1/128)
    //   the top: the DAC's full scale:     register 191    0 dB   (above it the codec adds digital gain, which
    //                                                             clips a full-scale signal: never used)
    // (The old 0-100 setting's default, 70, was about -10 dB: 32 dB louder than comfortable.)
    //
    // The levels:
    //   0          silent: register 0 (-95.5 dB, nothing heard)
    //   1 to 31    the quiet end, 1 dB a level (two registers): register 35 + 2 (n - 1), -78 dB to -48 dB. Level 1
    //              is the quietest heard (mark 1).
    //   31 to 127  0.5 dB a level, the codec's finest step: register 95 + (n - 31), -48 dB to 0 dB. Level 43 is
    //              the default (mark 2, register 107, -42 dB); level 127 the DAC's full scale.
    // From the quietest heard to full scale is 78 dB, 156 of the codec's steps: 127 levels hold them with the
    // codec's own 0.5 dB where people listen (from -48 dB up, the default among them) and 1 dB at the quiet end.
    // Every level is exactly a register: nothing between two registers is rounded either way.
    //
    // The recommended output (for a firmware, a user, a support answer):
    //   - Comfortable listening on headphones is around level 43 (-42 dB) with music normalised to full scale
    //     (about -10 dBFS RMS, CardenzaSynth's output). That is the default.
    //   - Higher levels are for quieter programs (a firmware whose mix sits far under full scale), less
    //     sensitive or high-impedance headphones, or a line input after the jack: each 12 levels above 31 is
    //     +6 dB. Levels near 127 put the DAC's full scale on the jack: loud on most headphones.
    //   - Lower levels (1 to 31) are for quiet rooms and sensitive in-ear headphones.
    //   - Above 0 dB (register 191): never. The codec's digital gain clips there; a firmware that needs more level
    //     raises its own mix.
    //
    // The anchors sit on the "green" registers, every 6 dB down from full scale (12 registers apart: 191, 179,
    // ... 107, ... 95, ... 35): there the codec's multiplier is an exact 1/2^n (-6.02 dB each, 0.02 dB from
    // the register's -6.0), a level that scales the samples as a shift does. Level 1 is x 1/8192 (2^-13, -78 dB),
    // level 31 x 1/256 (-48 dB, where the steps become 0.5 dB), level 43 x 1/128 (-42 dB, the default), level 127
    // x 1 (0 dB). Every register is a clean digital step all the same: the green ones are the round numbers.
    //
    // The volume limit (Id::VolumeLimit) is a level too, 31 to 127 (default 127): it never goes under -48 dB, so
    // a limit cannot make the board all but silent.
    //
    // Before 2026-12-01 the volume was 0-100 on a curve, -60 (1 - v / 100)^1.5 dB ("Legacy" below), kept in the
    // flash as hal_system/volume and volume_max. Those keys are still written beside the new ones, as the nearest
    // value on the old curve, so an older firmware (an older HAL) plays the board at the same loudness; and a
    // value an older firmware changed is taken back at the next start (FromFlash).
    inline constexpr int kVolumeLevels = 128;
    inline constexpr int kVolumeTopLevel = 127;      // register 191: 0 dB, the DAC's full scale
    inline constexpr int kVolumeQuietestLevel = 1;   // register 35: -78 dB, the quietest heard (mark 1)
    inline constexpr int kVolumeFineLevel = 31;      // register 95: -48 dB; 0.5 dB a level from here up
    using Settings::kVolumeDefaultLevel;              // 43, register 107: -42 dB, the most comfortable (mark 2)
    inline constexpr uint8_t kCodecUnityRegister = 191;
    // The codec's volume register for each level, 0 to 127.
    inline constexpr uint8_t kVolumeRegisters[kVolumeLevels] = {
          0,                                               // level 0: silent
         35,  37,  39,  41,  43,  45,  47,  49,  51,  53,  // levels 1-10: -78 to -69 dB (1 dB a level)
         55,  57,  59,  61,  63,  65,  67,  69,  71,  73,  // levels 11-20: -68 to -59 dB
         75,  77,  79,  81,  83,  85,  87,  89,  91,  93,  // levels 21-30: -58 to -49 dB
         95,  96,  97,  98,  99, 100, 101, 102, 103, 104,  // levels 31-40: -48 to -43.5 dB (0.5 dB a level)
        105, 106, 107, 108, 109, 110, 111, 112, 113, 114,  // levels 41-50: -43 to -38.5 dB (43: -42 dB, the default)
        115, 116, 117, 118, 119, 120, 121, 122, 123, 124,  // levels 51-60: -38 to -33.5 dB
        125, 126, 127, 128, 129, 130, 131, 132, 133, 134,  // levels 61-70: -33 to -28.5 dB
        135, 136, 137, 138, 139, 140, 141, 142, 143, 144,  // levels 71-80: -28 to -23.5 dB
        145, 146, 147, 148, 149, 150, 151, 152, 153, 154,  // levels 81-90: -23 to -18.5 dB
        155, 156, 157, 158, 159, 160, 161, 162, 163, 164,  // levels 91-100: -18 to -13.5 dB
        165, 166, 167, 168, 169, 170, 171, 172, 173, 174,  // levels 101-110: -13 to -8.5 dB
        175, 176, 177, 178, 179, 180, 181, 182, 183, 184,  // levels 111-120: -8 to -3.5 dB
        185, 186, 187, 188, 189, 190, 191,                 // levels 121-127: -3 to 0 dB
    };
    // The rule the table is written from (above): checked against every entry at compile time.
    constexpr int VolumeRuleRegister(int level)
    {
        return level <= 0 ? 0 : level <= kVolumeFineLevel ? 35 + 2 * (level - 1) : 95 + (level - kVolumeFineLevel);
    }
    constexpr bool VolumeTableFollowsRule()
    {
        for (int level = 0; level < kVolumeLevels; ++level)
            if (kVolumeRegisters[level] != VolumeRuleRegister(level)) return false;
        return true;
    }
    constexpr bool VolumeTableRises()
    {
        for (int level = 1; level < kVolumeLevels; ++level)
            if (kVolumeRegisters[level] <= kVolumeRegisters[level - 1]) return false;
        return true;
    }
    static_assert(sizeof(kVolumeRegisters) == kVolumeLevels, "a register for every level, 0 to 127");
    static_assert(VolumeTableFollowsRule(), "the table is the rule: 1 dB a level to level 31, 0.5 dB a level after");
    static_assert(VolumeTableRises(), "every level louder than the one under it");
    static_assert(kVolumeRegisters[0] == 0 && kVolumeRegisters[kVolumeTopLevel] == kCodecUnityRegister,
                  "silent at 0, the DAC's full scale (0 dB) at 127, never above it");
    static_assert(kVolumeRegisters[kVolumeQuietestLevel] == 35 && kVolumeRegisters[kVolumeFineLevel] == 95 &&
                      kVolumeRegisters[kVolumeDefaultLevel] == 107,
                  "the marks: -78 dB the quietest heard, -48 dB the fine steps, -42 dB the default");
    // The green anchors: 12 registers (6 dB) apart from full scale, an exact 1/2^n.
    static_assert((kCodecUnityRegister - kVolumeRegisters[kVolumeQuietestLevel]) % 12 == 0 &&
                      (kCodecUnityRegister - kVolumeRegisters[kVolumeFineLevel]) % 12 == 0 &&
                      (kCodecUnityRegister - kVolumeRegisters[kVolumeDefaultLevel]) % 12 == 0,
                  "the anchors are on x 1/2^n registers");

    // The codec's register for level `level` (clamped to 0..127).
    uint8_t VolumeRegister(int level);
    // The level in half decibels below full scale, as the codec has it: (register - 191), -191 at 0 (-95.5 dB,
    // silent), -84 at 43, 0 at 127. Integers: for text without float formatting (system/menu).
    int VolumeHalfDb(int level);
    // The level in dB: -78 at 1, -42 at 43, 0 at 127; -95.5 at 0 (the codec's register 0: silent). Public since
    // 2026-12 (Settings::VolumeDb); the name here stays.
    using Settings::VolumeDb;
    // The same as text: "-78 dB", "-41.5 dB", "0 dB" (ASCII, integers only; at most 10 bytes with the NUL).
    void VolumeDbText(int level, char* out, std::size_t size);
    // The linear gain of the level, for a simulator: 10^(dB / 20); exactly 0 at level 0, 1 at 127 (public:
    // Settings::VolumeGain).
    using Settings::VolumeGain;
    // The level nearest `db` (1 to 127; the quieter on a tie): what a loudness given in dB is on the board.
    int VolumeLevelForDb(float db);

    // ---- The volume before 2026-12-01: 0-100 on a curve (kept in hal_system/volume and volume_max) ---------
    // An old value's level in dB: -60 (1 - v / 100)^1.5 (0 at 100, -9.86 at 70, -21.2 at 50, -59.1 at 1); 0 is
    // silent (-infinity).
    float LegacyVolumeDb(int percent);
    // The old value nearest a level by dB (0 at level 0, at least 1 above): what an older firmware is given
    // (public: Settings::LegacyVolumeFromLevel).
    using Settings::LegacyVolumeFromLevel;
    // The level nearest an old value by dB (0 at 0, at least 1 above): an older firmware's choice, kept.
    int VolumeLevelFromLegacy(int percent);

    // ---- In the flash (docs/SETTINGS.md) --------------------------------------------------------------
    // Where each setting is in the NVS partition: namespace, key and type (NVS's: 0x01 u8, 0x14 i32).
    struct Stored {
        const char* nameSpace;
        const char* key;
        uint8_t type;
    };
    inline constexpr char kNamespace[] = "hal_system";
    inline constexpr char kLauncherNamespace[] = "launcher";
    inline constexpr uint8_t kTypeU8 = 0x01;
    inline constexpr uint8_t kTypeI32 = 0x14;
    extern const Stored kStored[kCount];
    // The key an older HAL kept the same setting in, still written beside kStored's (nameSpace nullptr: none):
    // the volume and its limit before 2026-12-01, hal_system/volume and volume_max, u8 0-100 and 10-100 on the old
    // curve (LegacyVolumeDb). Written as ToLegacy gives it, whenever the setting is written.
    extern const Stored kLegacyStored[kCount];
    // `value` of `id` as its legacy key keeps it: the old value nearest by dB (the limit at least 10).
    int ToLegacy(Id id, int value);
    // A value read from the flash as the setting (the Launcher's brightness never under 10 and 0 meaning
    // 100, its language codes; out of range: the default).
    int FromStored(Id id, int32_t stored);

    // What the flash holds for one key.
    struct Raw {
        bool found = false;
        int32_t value = 0;
    };
    // Every setting's key (kStored) and its legacy key (kLegacyStored), as read at the start.
    struct FlashRead {
        Raw key[kCount];
        Raw legacy[kCount];
    };
    struct Loaded {
        Values values;
        uint32_t found = 0;  // a bit per id: one of its keys was there
    };
    // The settings the flash gives (nothing is written: the same flash gives the same values at every start).
    // A setting with a legacy key (the volumes):
    //   - its key in range, and the legacy key missing or as ToLegacy gives it: the key's level;
    //   - the legacy key in range but not as ToLegacy gives the key's value (an older firmware changed it since):
    //     the legacy value's level (VolumeLevelFromLegacy), the same loudness, in the setting's range;
    //   - no key of its own (a board from before 2026-12-01): the volume starts at the default, level 43, whatever
    //     the old key holds (the user's decision: the old default 70 is -10 dB, far too loud on headphones); the
    //     limit is the old limit's level;
    //   - neither: the default (level 43; the limit 127).
    // Then the volume is kept under the limit, as Set would.
    Loaded FromFlash(const FlashRead& read);

    // When to write. Changes are written once they have rested kSettleMs, never while the system menu is
    // open (it writes when it closes: Flush), and only what differs from what the flash holds.
    inline constexpr uint32_t kSettleMs = 1000;
    class WritePlan {
      public:
        // The values the flash holds (read at the start; `found`: a bit per id that was there).
        void Loaded(const Values& values, uint32_t found);
        // A change at `nowMs`.
        void Changed(uint32_t nowMs);
        // The ids that differ from the flash.
        uint32_t Dirty(const Values& values) const;
        // Time to write: something differs, it has rested, the menu is closed (or a flush was asked).
        bool Due(const Values& values, uint32_t nowMs, bool menuOpen, bool flush) const;
        // `written` (a bit per id) is in the flash now, as in `values`.
        void Written(const Values& values, uint32_t written);
        // The value is in the flash, or was set this run.
        bool Stored(Id id) const { return (stored_ >> Index(id)) & 1; }
        void MarkSet(Id id) { stored_ |= 1u << Index(id); }

      private:
        Values flash_{};
        uint32_t found_ = 0;   // in the flash
        uint32_t stored_ = 0;  // found_ and set since
        uint32_t changedAt_ = 0;
        bool changed_ = false;
    };

}  // namespace CardenzaHAL::Settings::detail

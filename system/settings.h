#pragma once

#include <cstdint>

// The board's system settings (the user's request 2026-11-23: "像是亮度、输出音量等等，这些应该作为全局的系统设置 ...
// 所有使用HAL的固件都通用，能够读取。放置在Flash里面"): the same values in every firmware on CardenzaHAL, kept in
// the board's flash by the HAL, shown and changed in the system menu (HOME > Settings, system/menu.h) and over
// USB (docs/usb-dev.md, `203cli board settings`).
//
//   Volume            the output volume, a level 0 to 127 (since 2026-12-01; 0-100 before): each level one step of
//                     the codec's volume register, from a table measured by ear (system/settings_logic.h,
//                     docs/SETTINGS.md): 0 silent, 1 the quietest heard (-78 dB), 1 dB a level to 31 (-48 dB),
//                     then 0.5 dB a level to 127 (0 dB, the DAC's full scale); 43 (-42 dB) is the default, the
//                     comfortable level on headphones with music at full scale
//   VolumeLimit       the most Volume may be, a level 31 to 127 (default 127): every Set keeps Volume under it
//   ScreenBrightness  the backlight, 10 to 100 % (default 100): the 203 Launcher's own setting, the same
//                     light in the Launcher, the menu and every firmware
//   KeyBrightness     the key lights' master level, 0 to 15 (default 15; Keyboard::setLEDGlobalBrightness)
//   Language         the 203 Launcher's language (its NVS value launcher/lang): 0 English, 1 简体中文,
//                     3 日本語, 4 Bahasa Indonesia, 5 Tiếng Việt (2 reads as 1)
//   WebUsbLanding     whether the USB device names the 203 community's page to web browsers (the WebUSB
//                     landing page: every Chromium browser running shows a notice when the board is plugged
//                     in): 0 the first time only (the default: a new board shows the notice at its first
//                     connection, then never again), 1 always, 2 never. It takes effect at the next time the
//                     computer finds the device (plugging in, a restart); WebUSB itself works either way
//   WebUsbSeen        1 once the board has been seen: its first connection to a computer with the page
//                     offered, or a 203 tool or the community's website (the USB system command 0x46,
//                     usb/usb.h); Reset clears it, so the page is named again the next time
//   ScreenshotUpload  1 (the default): screenshots (HOME + space, screenshot/screenshot.h) go up to the community
//                     account the board is bound to, private, when the board is online; 0: they stay on the card
//
// CardenzaHAL::Init reads them (without writing anything) and applies them before the firmware's first
// frame: the codec's volume, the backlight, the key lights' master level. A firmware reads them with Get and
// may offer its own shortcuts with Set. A firmware that sets those itself (Audio::SetVolume,
// Display::SetBrightness, Keyboard::setLEDGlobalBrightness) takes that part over from the setting until the
// setting changes again: a firmware made before these settings keeps working as it did.
//
// The microphone's gain is not one of them (the user, 2026-11-23: a firmware's, kept and given by the firmware):
// a firmware that records keeps its own and passes it to Mic::ApplyGain (mic/mic.h).
//
// Flash: written by the HAL only, in the NVS partition the 203 Launcher shares (docs/SETTINGS.md): the
// screen's brightness and the language as the Launcher's own keys (launcher/bright, launcher/lang), the rest
// in the namespace hal_system. Writing the flash stalls both cores' caches, so it is never done per change:
// once a second after the last change (or when the system menu closes, or at Flush), only what changed, on a
// task of the HAL's own, with the speaker faded out around it and the key lights dark (their scan is not in
// IRAM). A board whose NVS cannot be opened without erasing it keeps the settings for this run only.
namespace CardenzaHAL::Settings {

    enum class Id : uint8_t {
        Volume,
        VolumeLimit,
        ScreenBrightness,
        KeyBrightness,
        Language,
        WebUsbLanding,
        WebUsbSeen,
        ScreenshotUpload,
    };
    inline constexpr int kCount = 8;
    // WebUsbLanding's values.
    inline constexpr int kLandingFirstTime = 0;
    inline constexpr int kLandingAlways = 1;
    inline constexpr int kLandingNever = 2;

    struct Info {
        const char* key;   // its name over USB and in logs: volume, volume_limit, screen_brightness,
                           // key_brightness, language, webusb_landing, webusb_seen, screenshot_upload
        int min, max;
        int step;          // the system menu's step
        int defaultValue;
        const char* unit;  // "" or "%"
    };
    const Info& Describe(Id id);

    int Get(Id id);
    // Sets a value (clamped to its range; Volume to VolumeLimit too, and VolumeLimit lowers Volume; Language
    // to a language there is, else unchanged) and applies it at once. Returns the value now set. Written to
    // the flash about a second after the last change. Any task.
    int Set(Id id, int value);
    // Every setting to its default but the language (as the Launcher's own reset keeps it).
    void Reset();
    // The value came from the flash or was set since the start (not only the default).
    bool Stored(Id id);
    // What changed is written now; waits for it (at most about a second). For a firmware that restarts the
    // board itself right after a Set (the system menu's restarts, and esp_restart's shutdown, do it already).
    bool Flush();
    // Nothing waits to be written.
    bool Saved();

    // Told after a value changed (by the menu, USB, a Set or Reset), on the task that changed it: keep it
    // short. One listener (nullptr: none).
    using Listener = void (*)(Id id, int value, void* context);
    void SetListener(Listener listener, void* context);

    // ---- The volume's levels (Volume, VolumeLimit), for what a firmware shows of them or a simulator plays ------
    // (system/settings_logic.h has the table and the rest; pure, so a simulator links it too.)
    inline constexpr int kVolumeDefaultLevel = 43;  // -42 dB: the default, the most comfortable on headphones
    // A level in dB: -78 at 1, -42 at 43, 0 at 127; -95.5 at 0 (the codec's register 0: silent).
    float VolumeDb(int level);
    // A level's linear gain, for a simulator: 10^(dB / 20); exactly 0 at level 0, 1 at 127.
    float VolumeGain(int level);
    // The volume of before 2026-12-01 (0-100 on a curve) nearest a level by dB, for a firmware that still keeps
    // that number: 0 at level 0, at least 1 above.
    int LegacyVolumeFromLevel(int level);

}  // namespace CardenzaHAL::Settings

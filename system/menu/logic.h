#pragma once

#include <cstddef>
#include <cstdint>

#include "system/settings_logic.h"
#include "ui/panel.h"
#include "ui/words.inc"

namespace CardenzaHAL::UI::launcher {
}

namespace CardenzaHAL::SystemMenu {
// The 203 Launcher's drawing code the menu runs (ui/launcher/), by the name the menu has always given it.
namespace launcher = UI::launcher;
}

// The system menu's decisions and drawing (system/menu.h), pure: no ESP-IDF, so the host tests check them
// (tests/system_menu_test.cpp). system/menu.cpp runs them on the device.
namespace CardenzaHAL::SystemMenu::detail {

    // The menu's words (ui/words.inc, shared with the screenshot's card). Declared here, so that they come before
    // the Launcher's names of its own (its kLanguageCount) where the menu uses both.
    using UI::words::kLanguageCodes;
    using UI::words::kLanguageCount;
    using UI::words::kLanguageNames;
    using UI::words::kTextCount;
    using UI::words::kTexts;
    using UI::words::TextId;
    using namespace UI::words;  // TextId's names (kTitle, kContinue, ...)

    // When the menu opens: screenshot/logic.h (HomeGesture), with the screenshots' HOME + space (the user,
    // 2026-11-24): a short press of HOME, once it is let go.

    // The main list (system/menu.h): Continue, Settings, Back to Launcher, Restart, Turn off, About this
    // device, Download mode.
    enum class Item : uint8_t { Continue, Settings, Launcher, Restart, PowerOff, About, Download };
    inline constexpr int kItemCount = 7;
    inline constexpr int kVisibleRows = 4;  // as the Launcher's lists on the Cardenza

    enum class Key : uint8_t { None, Up, Down, Select, Back };

    // The Launcher's navigation keys on the Cardenza (203-launcher src/platform/board.cpp): ; up, . down,
    // , and / previous and next (here up and down: the list is vertical), ENTER select, ESC and del
    // back; the side key selects too. Matrix positions as CardenzaHAL::Keyboard reports them (x the
    // column 0-13, y the row 0-3 from the top).
    struct NavigationKey {
        int8_t x, y;
        Key key;
    };
    inline constexpr NavigationKey kNavigationKeys[] = {
        {11, 2, Key::Up},      // ;
        {11, 3, Key::Down},    // .
        {10, 3, Key::Up},      // ,
        {12, 3, Key::Down},    // /
        {13, 2, Key::Select},  // ENTER
        {0, 0, Key::Back},     // ESC (`)
        {13, 0, Key::Back},    // del
    };
    Key KeyAt(int x, int y);

    // The pages (the user's request 2026-11-23: the board's settings and what it is, in this menu):
    //   Main      the list above
    //   Settings  a row per setting with its value on the right (the Launcher's Display page), and Reset
    //   Value     one setting being changed: its value large over a track (the Launcher's Backlight page);
    //             ; , less, . / more (as the Launcher's: up and previous less), live; ENTER keeps, ESC puts
    //             back what it was. The volumes show their level (0-127) and, small beside it, what it is in dB;
    //             a press is one level (0.5 or 1 dB); held, see Apply and CalmRepeat
    //   Language  the Launcher's languages, each in its own script (its Language card); ENTER takes one
    //   Landing   the browser notice (Settings::Id::WebUsbLanding): first time only, always, never; a list like
    //             the languages', ENTER takes one (from the next time a computer finds the board)
    //   Reset     the Launcher's question with two buttons, Cancel focused (its uiConfirm)
    //   About     what the board runs and has (the rows of the Launcher's About)
    // ESC (or del) goes back a page; on the main page it is Continue.
    enum class Page : uint8_t { Main, Settings, Value, Language, Reset, About, Landing };

    // The Settings page's rows.
    // ScreenshotUpload: on or off, ENTER switches it in place (screenshot/screenshot.h); its detail says how a
    // screenshot is taken (HOME + space).
    enum class Row : uint8_t { Volume, VolumeLimit, ScreenBrightness, KeyBrightness, Language, WebUsbLanding, ScreenshotUpload, Reset };
    inline constexpr int kRowCount = 8;
    // The browser notice's choices, in Settings::Id::WebUsbLanding's values: first time only, always, never.
    inline constexpr int kLandingChoices = 3;
    // The setting of a row (Reset: none, Volume's).
    Settings::Id RowSetting(Row row);

    struct ListState {
        int selected = 0;
        int scroll = 0;
    };
    struct State {
        Page page = Page::Main;
        ListState main, settings, language, landing;
        int button = 1;                            // Reset's focused button: 0 Reset, 1 Cancel
        Settings::Id editing = Settings::Id::Volume;  // the Value page's setting
        int original = 0;                          // its value when the page opened
        Settings::detail::Values values = Settings::detail::Defaults();  // as the menu shows them
    };
    struct Outcome {
        bool close = false;        // back to the firmware (Continue, or ESC on the main page)
        bool leave = false;        // Back to Launcher, Restart, Turn off or Download mode: `item`
        Item item = Item::Continue;
        bool changed = false;      // repaint
        bool page = false;         // another page: drawn at once, a new selection bar
        bool set = false;          // set `id` to `value` now (already in State::values)
        Settings::Id id = Settings::Id::Volume;
        int value = 0;
        bool reset = false;        // every setting to its default but the language (Settings::Reset)
    };
    // Up and Down stop at the ends (no wrap, as the Launcher's lists); the view scrolls to keep the
    // selection in sight. A list of `count` rows.
    bool Move(ListState& list, int delta, int count);
    // `fast`: an Up or Down held past the fast repeat (KeyRepeat::Fast): the volumes' value page then moves
    // kVolumeFastStep levels a repeat (a press and the first 1.5 s of repeats stay one level each, to stop
    // exactly where wanted). Never louder in a rush: the volume is raised fast only up to the default level (43,
    // -42 dB, comfortable on headphones), where a fast raise stops; at and above it a raise is one level (0.5 dB)
    // a repeat, and the repeat stays calm (CalmRepeat). Lowering it, and the limit, go fast either way.
    inline constexpr int kVolumeFastStep = 4;
    Outcome Apply(State& state, Key key, bool fast = false);
    // The held key raises the volume at or above the default level on its value page: KeyRepeat then repeats it
    // calmly, every kKeyRepeatMs (110 ms) after the first 400 ms and never faster: at most 0.5 dB a repeat,
    // about 4.5 dB/s, 43 to 127 in about 9 s (the user's headphones, 2026-12-01: a key held must not race the
    // volume to full scale).
    bool CalmRepeat(const State& state, Key held);

    // A key held down, as the menu sees it: the first press at once, then repeats for Up and Down only (a
    // held Select or Back must not run on into what comes after it), when the Launcher's lists repeat
    // (its uiKeyRepeatDue: after 400 ms every 110 ms, after 1.5 s every 50 ms).
    class KeyRepeat {
      public:
        // `held` is the key down now (None: none). Returns the key to act on at this moment, or None. `calm`:
        // repeat at the slow rate only (CalmRepeat), however long it is held.
        Key Update(Key held, uint32_t nowMs, bool calm = false);
        // Up or Down held long enough to repeat fast (the Launcher's 1.5 s), and not calm.
        bool Fast(uint32_t nowMs) const;

      private:
        Key held_ = Key::None;
        uint32_t since_ = 0;
        uint32_t last_ = 0;
        bool calm_ = false;
    };

    // The Launcher's NVS value launcher/lang (0 English, 1 Simplified Chinese, 2 read as 1, 3 Japanese,
    // 4 Indonesian, 5 Vietnamese; anything else English) as an index into kTexts.
    int LanguageIndex(int launcherLang);

    // What the About page says (system/menu.cpp gathers it as the page opens). ASCII; empty: not known.
    struct AboutInfo {
        char firmware[40] = "";   // the firmware's name
        char version[40] = "";    // its version
        char launcher[40] = "";   // the 203 Launcher's version (empty: no Launcher on this board)
        char hal[24] = "";        // the HAL's commit at build time ("+": with local changes)
        char mac[20] = "";        // as the Launcher's About shows it
        uint32_t flashBytes = 0;  // the flash the firmware sees
        uint32_t psramBytes = 0;  // 0: none
        bool card = false;        // an SD card is mounted
        uint64_t cardBytes = 0, cardFree = 0;
    };

    // What the screen shows.
    struct View {
        int language = 0;            // index into kTexts
        State state;
        const char* firmware = "";   // Continue's detail: the firmware's name and version (ASCII)
        bool releasePrompt = false;  // "Release HOME" under the chosen row
        bool backHeld = false;       // ESC or del down: the rail's back arrow dims, as in the Launcher
        const AboutInfo* about = nullptr;
    };

    // A setting's value as the menu writes it: "70", "80%", "+6 dB" (ASCII; at most 15 bytes). The
    // language's is its name (kLanguageNames).
    void ValueText(Settings::Id id, int value, char* out, std::size_t size);
    // A size as the About page writes it: "16 MB", "29.7 GB".
    void SizeText(uint64_t bytes, char* out, std::size_t size);

    inline constexpr int kWidth = 240;
    inline constexpr int kHeight = 135;

    // ---- How it comes and goes (system/menu.cpp) ---------------------------------------------------------
    // The user, 2026-11-18: "直接点按，就直接一个 dither 变暗变低饱和屏幕，然后再让它这个界面显示出来" and
    // "必须要让它只保持黑白灰". A press of HOME: the firmware's picture (its last frame) goes dark and grey
    // through an ordered dither (the backdrop, one frame), and after kBackdropMs the menu comes through it,
    // pixel by pixel in the dither's order (kDissolveSteps frames: every pixel is the backdrop's or the
    // menu's, never a mix, so nothing on the screen has a colour). The panel has no tearing-effect line: a
    // dissolve can be written across its scan without a seam, a slide of the whole screen cannot. Continue:
    // the backdrop again (the firmware's latest frame) for kCloseMs, then the firmware's picture.
    inline constexpr uint32_t kBackdropMs = 70;
    inline constexpr int kDissolveSteps = 4;
    inline constexpr uint32_t kCloseMs = 60;

    // The 4x4 ordered dither's threshold at a pixel: 0 to 15.
    int Bayer(int x, int y);
    // The backdrop at (x, y) over the firmware's pixel there (RGB565 as the panel takes it): its luma
    // (Rec. 709), darkened to two fifths and dithered to the greys 0, 32, 64, 96 and 128.
    uint8_t BackdropGrey(uint16_t firmwarePixel, int x, int y);
    // Without the firmware's picture: a dark dithered field.
    uint8_t BackdropField(int x, int y);
    // At dissolve step `step` (0: the backdrop alone, kDissolveSteps: the menu alone) the pixel is the menu's.
    bool Dissolved(int x, int y, int step);
    // The grey the screen shows at (x, y) at dissolve step `step`: the menu's (`menuGrey`) or the backdrop's
    // over `firmwarePixel` (null: no picture). Everything the menu puts on the panel is PanelGrey of this.
    uint8_t SceneGrey(int step, uint8_t menuGrey, const uint16_t* firmwarePixel, int x, int y);

    // A grey as the HAL's panel takes it, and whether a pixel is one (ui/panel.h): the menu shows black, white
    // and grey only.
    using UI::PanelGrey;
    using UI::PanelNeutral;

    // The backlight as the Launcher sets it on the Cardenza (its src/platform/board.cpp backlightDuty): the
    // duty of its brightness setting `percent` (its NVS value launcher/bright: 10 to 100, 0 or missing 100)
    // out of `full`. The menu shows at this duty and at the Launcher's PWM frequency, whatever the firmware's
    // brightness: the same white as the Launcher's.
    int LauncherBrightness(bool found, int32_t stored);
    int LauncherBacklightDuty(int percent, int full);

    // Reading one value from the NVS partition without the NVS library (nothing is written). One page
    // (4096 bytes) at a time: first every page for the namespace's index, then every page for the value.
    // ESP-IDF 5.3's layout (components/nvs_flash/src/nvs_types.hpp, nvs_page.hpp).
    inline constexpr std::size_t kNvsPageBytes = 4096;
    // The index of namespace `name` if this page defines it (0: not here).
    uint8_t NvsNamespaceIndex(const uint8_t* page, const char* name);
    // The u8 `key` of namespace `index` if this page holds it.
    bool NvsFindU8(const uint8_t* page, uint8_t index, const char* key, uint8_t& value);
    // The i32 `key` of namespace `index` if this page holds it.
    bool NvsFindI32(const uint8_t* page, uint8_t index, const char* key, int32_t& value);

}  // namespace CardenzaHAL::SystemMenu::detail

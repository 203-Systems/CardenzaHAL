# The board's settings

Since 2026-11-23 (the user: "像是亮度、输出音量等等，这些应该作为全局的系统设置 … 所有使用HAL的固件都通用，能够读取。放置在Flash里面"),
the output volume, its limit, the screen's and the key lights' brightness and the language are the board's, not a firmware's: the same in every firmware on CardenzaHAL, kept in the board's flash by the HAL,
changed in the system menu (HOME > Settings) or over USB (`203cli board settings`), read and set by a firmware
through [`system/settings.h`](../system/settings.h).

| Setting (USB key) | Range | Default | What the HAL does with it |
| --- | --- | --- | --- |
| Volume (`volume`) | a level, 0–127 | 43 (-42 dB) | the codec's volume register for that level ([the volume table](#the-volume-table)): 0 silent, 1 -78 dB (the quietest heard), 1 dB a level to 31 (-48 dB), then 0.5 dB a level to 127 (0 dB, the DAC's full scale). 0–100 on a curve before 2026-12-01 |
| Volume limit (`volume_limit`) | a level, 31–127 | 127 (0 dB) | the most the volume may be: every way of setting it (menu, firmware, USB) stays under it, and lowering it lowers the volume with it. Never under 31 (-48 dB), so a limit cannot make the board all but silent |
| Screen brightness (`screen_brightness`) | 10–100 % | 100 | the backlight on the 203 Launcher's duty curve and at its 256 Hz PWM: the same light in the Launcher, the menu and every firmware |
| Key lights (`key_brightness`) | 0–15 | 15 | the key lights' master level (`Keyboard::setLEDGlobalBrightness`) |
| Language (`language`) | the Launcher's codes: 0 English, 1 简体中文, 3 日本語, 4 Bahasa Indonesia, 5 Tiếng Việt | 0 | the system menu's words, and the Launcher's own language; a firmware may follow it |
| WebUSB page (`webusb_landing`) | 0 the first time only, 1 always, 2 never | 0 | whether the USB device names the 203 community's page to web browsers (the WebUSB landing page: every Chromium browser running shows a notice for it at each plug-in); a new board shows the notice once, at its first connection; from the next time a computer finds the device. In the system menu: Settings > Browser notice (网页提示) |
| Seen (`webusb_seen`) | 0, 1 | 0 | 1 once the board has been seen: its first connection with the page offered, or a 203 tool or the community's website (system command 0x46, [usb-dev.md](usb-dev.md)); with `webusb_landing` 0 the page is named no more; not in the menu |
| Upload screenshots (`screenshot_upload`) | 0 off, 1 on | 1 | screenshots (HOME + space, [SCREENSHOTS.md](SCREENSHOTS.md)) are queued and uploaded, private, to the community account the board is bound to while it is online; off, they stay on the card. In the menu a switch (ENTER turns it over) |

Reset (in the menu, `Settings::Reset`, `203cli board settings reset`) puts every one back to its default but the
language, as the Launcher's own reset keeps it.

## The volume table

Since 2026-12-01 (the user: "确保我们可以做到128级音量的表是非常好的映射与推荐输出值范围注释说明 … 1点是听觉最小，也就是可以作为我们一档音量,最低音量. 2是属于我这一个耳机下，我觉得最舒服的音量。最大音量就保持DAC所输出的最大音量范围就好")
the volume is a level, 0 to 127, and each level is one value of the codec's volume register: the ES8156's register
0x14, 0.5 dB a step, 0 is -95.5 dB, 191 (0xBF) is 0 dB, the DAC's full scale. The table is written out, level by
level, in [`system/settings_logic.h`](../system/settings_logic.h) (`kVolumeRegisters`, checked against the rule
below and to rise at every level when it compiles, and in `tests/settings_test.cpp`). Nothing is computed or rounded
on the way: a level is the same sound in every firmware, in the web target and here.

**Where it comes from.** Marks set by ear on the board, on the user's headphones, with
[`examples/volume-check`](../examples/volume-check) (sawtooth music normalised to -10 dBFS RMS with peaks at -1 dBFS,
about what CardenzaSynth's output carries), stepping the register half a decibel at a time:

| Mark | Register | Level | dB | Multiplier |
| --- | --- | --- | --- | --- |
| 1, the quietest still heard | 35 | 1 | -78 | x 1/8192 |
| 2, the most comfortable | 107 | 43 (the default) | -42 | x 1/128 |
| The top: the DAC's full scale | 191 | 127 | 0 | x 1 |

Above register 191 the codec adds digital gain, which clips a full-scale signal: no level goes there. (The old
0–100 setting's default, 70, was about -10 dB: 32 dB louder than comfortable.)

**The levels.**

| Levels | Register | dB | Step | For |
| --- | --- | --- | --- | --- |
| 0 | 0 | (-95.5) | | silent |
| 1–31 | 35 + 2 (n - 1) | -78 to -48 | 1 dB | the quiet end: quiet rooms, sensitive in-ear headphones. Level 1 is the quietest heard |
| 31–127 | 95 + (n - 31) | -48 to 0 | 0.5 dB, the codec's finest | where people listen: 43 (-42 dB) is the default, 127 the DAC's full scale |

From the quietest heard to full scale is 78 dB, 156 of the codec's steps: 127 levels hold it with the codec's own
half decibel from -48 dB up and a whole decibel at the quiet end. Every level is exactly a register.

**Recommended output.** How loud a firmware itself should play, so that a level is as loud in every one, is
[LEVELS.md](LEVELS.md): one note -18 dBFS RMS (-15 on an instrument that plays one at a time), everything together -12.

- Comfortable listening on headphones is around **level 43 (-42 dB)** with music normalised to full scale (about
  -10 dBFS RMS, CardenzaSynth's output). It is the default.
- Higher levels are for quieter programs (a firmware whose mix sits far under full scale), less sensitive or
  high-impedance headphones, or a line input after the jack: each 12 levels above 31 is +6 dB. Levels near 127 put
  the DAC's full scale on the jack: loud on most headphones.
- Lower levels (1–31) are for quiet rooms and sensitive in-ear headphones.
- Above 0 dB: never. A firmware that needs more level raises its own mix (under full scale).
- Never louder in a rush: a held key in the HOME menu raises the volume above the default only a level (0.5 dB)
  every 110 ms, about 4.5 dB/s (`CalmRepeat` in `system/menu/logic.h`); lowering it, and raising it under the
  default, may go 4 levels a repeat. A firmware's own volume keys should do the same.

**The green anchors.** Every 12 registers (6 dB) down from full scale the codec's multiplier is an exact 1/2^n
(-6.02 dB each, 0.02 dB from the register's -6.0): a level there scales the samples as a shift does.
`examples/volume-check` shows those registers in green; the table's anchors are on them: level 1 x 1/8192 (-78 dB),
level 31 x 1/256 (-48 dB, where the steps become 0.5 dB), level 43 x 1/128 (-42 dB, the default), level 127 x 1
(0 dB). Every register is a clean digital step all the same: the green ones are the round numbers.

A table at a glance (every level is in `kVolumeRegisters`):

| Level | 0 | 1 | 10 | 20 | 31 | 43 | 55 | 67 | 79 | 91 | 103 | 115 | 127 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| Register | 0 | 35 | 53 | 73 | 95 | 107 | 119 | 131 | 143 | 155 | 167 | 179 | 191 |
| dB | silent | -78 | -69 | -59 | -48 | -42 | -36 | -30 | -24 | -18 | -12 | -6 | 0 |

For a firmware and a simulator, in [`system/settings.h`](../system/settings.h): `Settings::VolumeDb(level)`,
`VolumeGain(level)` (linear, 0 at level 0), `LegacyVolumeFromLevel(level)` (the old 0-100 number nearest a level)
and `kVolumeDefaultLevel` (43). The rest is `Settings::detail::` in
[`system/settings_logic.h`](../system/settings_logic.h) (`VolumeRegister(level)`, `VolumeDbText(level)` ("-42 dB"),
`VolumeLevelForDb(db)`; the four above keep their `detail::` names too); both are implemented in
`system/settings_logic.cpp`, which is pure (no ESP-IDF): a simulator may build it.

## For a firmware

- `CardenzaHAL::Init` reads them and applies them before your first frame: the codec starts at the volume, the
  screen lights at the brightness, the key lights at their level. You need do nothing; do not set these yourself
  at start (`Audio::SetVolume`, `Display::SetBrightness`, `Keyboard::setLEDGlobalBrightness`): a firmware that does
  takes that part over from the setting until the user changes the setting again, so firmware made before the
  settings keep working as they did, but their users' choice is lost at every start.
- `Settings::Get(id)`, `Settings::Set(id, value)` (clamped; returns what is set), `Settings::Describe(id)` (range,
  step, default, unit), `Settings::Reset()`, `Settings::SetListener` (told after every change, on the task that made
  it). A firmware may offer its own shortcut (a volume key) with `Set`: it is applied at once and written to the
  flash a second after the last change.
- A volume of its own (a mixer's master, a project's level) is the firmware's business and stays in the firmware:
  the board's volume is the output after it.
- The microphone's gain is not a board setting (the user, 2026-11-23: a firmware's, kept and given by the
  firmware; for a few hours that day it was one, `hal_system/mic_gain`, now left unread on a board that stored
  it). A firmware that records keeps its own gain with its own settings and passes it with
  the 16-bit samples read from `Mic::InputChannel()`: `Mic::ApplyGain(samples, count, gainDb)` (`mic/gain.h`:
  -12 to +36 dB, pure, also for host tests and simulators).
- Before restarting the board yourself right after a `Set`, call `Settings::Flush()` (the system menu's restarts
  and `esp_restart`'s shutdown do it already).

## In the flash

The NVS partition the 203 Launcher shares with every firmware (label `nvs`):

| Setting | Namespace | Key | Type |
| --- | --- | --- | --- |
| Screen brightness | `launcher` | `bright` | i32, 10–100 (the Launcher's own key: 0 or missing reads as 100) |
| Language | `launcher` | `lang` | u8 (the Launcher's own key: 2 reads as 1, anything unknown as 0) |
| Volume | `hal_system` | `vol_level` | u8, 0–127 (since 2026-12-01) |
| Volume limit | `hal_system` | `vol_limit` | u8, 31–127 (since 2026-12-01) |
| Volume, as before 2026-12-01 | `hal_system` | `volume` | u8, 0–100 on the old curve (written beside `vol_level`, below) |
| Volume limit, as before 2026-12-01 | `hal_system` | `volume_max` | u8, 10–100 on the old curve (written beside `vol_limit`) |
| Key lights | `hal_system` | `key_light` | u8, 0–15 |
| WebUSB page | `hal_system` | `usb_landing` | u8, 0–2 |
| Seen | `hal_system` | `usb_seen` | u8, 0–1 |
| Upload screenshots | `hal_system` | `shot_upload` | u8, 0 or 1 (the 203 Launcher reads it too) |

A missing key is its default; a value out of its range is the default too. Key names keep their meaning: a new
meaning takes a new key.

**The volumes, new keys and old.** Until 2026-12-01 the volume was 0–100 on a curve, -60 (1 - v/100)^1.5 dB at the
codec, in `volume`, and its limit 10–100 in `volume_max`. The levels have their own keys, and the old ones stay, so
a board moves between firmware built on either HAL at the same loudness (except once: a board's first start on this
HAL puts its volume at the default, below):

- Writing: the HAL writes a level to `vol_level` (`vol_limit`) and, beside it, the old value nearest it in dB to
  `volume` (`volume_max`, at least 10). An older firmware reads the old key and plays the same loudness (the old
  curve's quietest is -59 dB: levels 1–19, -78 to -60 dB, are its 1).
- Reading at the start (nothing is written then):
  - `vol_level` in range and `volume` missing or what the HAL would write beside that level: the level.
  - `volume` in range but not what goes with `vol_level` (an older firmware changed the volume since): the level
    nearest the old value in dB (70, -9.9 dB, is level 107, -10 dB; 0 is 0). The limit the same way, never under 31.
  - No `vol_level` (a board from before 2026-12-01): the volume starts at the default, level 43 (-42 dB), whatever
    `volume` holds; the user's decision, since the old default 70 is -10 dB, 32 dB over comfortable on headphones.
    The limit is the old limit's level, never under 31. Nothing is written until the volume is changed.
  - Neither: the default, level 43 (-42 dB); the limit 127.
  - Then the volume is kept under the limit.
  
  The flash is not changed by reading: the same keys give the same levels at every start, and the next change of
  the volume writes both keys again.
- The 203 Launcher's Reset settings erases `hal_system`: both keys go, and the board starts at level 43.

The volume's USB key stays `volume` (`203cli board settings`, [usb-dev.md](usb-dev.md)), its range now the levels:
the board says its range and the tools read it.

The screen's brightness and the language are the Launcher's own values, so the Launcher and every firmware show the
same, and a Launcher that never heard of these settings keeps working unchanged: it reads `launcher/lang` from NVS
at every start (a language chosen in the menu is the Launcher's at once), and writes `launcher/bright` with its own
settings. One difference until a Launcher reads its brightness from NVS first: a Launcher with an SD card takes its
brightness from its `config.conf` there, so a brightness chosen in a firmware shows in the Launcher only after the
Launcher's own Backlight page set it again, and the Launcher writes its card's value back to NVS when it saves its
settings (203-launcher's branch `feat/system-settings` reads NVS first and resets `hal_system` with its own reset).

## When the flash is written

Writing the flash stops the caches of both cores for as long as the write lasts: a few entries take a fraction of
a millisecond, a page the NVS library erases tens of milliseconds. Code in flash stops meanwhile: the firmware's
sound (its render task: the I2S DMA then sends silence, a click), and interrupts not in IRAM (the key lights' scan:
the row it had lit stays lit at full duty, a flash of light; CardenzaSynth saw it on 2026-11-05). So the HAL:

- never writes per change: a change is applied at once and written when it has rested a second (`Set`, USB), when
  the system menu closes (what changed while it was open), at `Flush`, or at `esp_restart` (its shutdown handler);
  only what differs from what the flash holds, nothing when nothing changed;
- writes on a task of its own (priority 2, a 4 KB stack in internal RAM while it exists, gone 3 s after its last
  write), never on the firmware's;
- first fades the speaker out (the codec's volume in 12 steps, about 25 ms: `Audio::detail::Duck`, from the output's
  level and back to exactly it, whichever way it was set: the volume setting's register, a firmware's own
  `Audio::SetVolume`; a level set meanwhile is kept for the way back up), and holds the
  key lights dark from the scan's next step (`Keyboard::detail::HoldLightsDark`: the keys are still read), then
  writes, then brings both back: a short dip in the sound and a blink of the key lights in place of a click and a
  flash;
- opens NVS read-write only for the write, as Net's handover does: `nvs_flash_init_partition` when nobody has it
  open (a firmware that has it open keeps it), `nvs_flash_deinit_partition` after; never an erase: a partition that
  would need one (`ESP_ERR_NVS_NO_FREE_PAGES`, `ESP_ERR_NVS_NEW_VERSION_FOUND`) is the Launcher's to repair, and the
  settings are kept for this run only;
- reads at the start without the NVS library and without writing (the partition through the cache, page by page,
  as the system menu has always read the Launcher's values), so a start never writes the flash.

The write and the HAL's other NVS writer (Net's handover, `l_pending`) and reader take one lock
(`System::detail::NvsWriteMutex`), since each may open and close the partition.

## Over USB

The settings are part of the HAL's system channel in every firmware that starts USB, also when the development
channel is off (`CONFIG_CARDENZA_HAL_USB_DEV`): `SETTINGS`, `SETTING_GET`, `SETTING_SET` and `SETTINGS_RESET` in
[usb-dev.md](usb-dev.md); `203cli board settings` on the computer.

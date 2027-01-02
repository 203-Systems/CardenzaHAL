# What is in the HAL, what it costs, and how to leave it out

[中文](FEATURES.zh-CN.md)

One list of every feature, for the person or the coding agent who decides what a firmware carries. How each one is
used is in the [README](../README.md); this page is only for choosing.

**The short answer**

1. Leave the defaults alone until you have a reason (the image is too large, or internal RAM runs short).
2. The first thing to look at is then **community presence**: it is the one large item, and on by default. A small
   firmware is 0.60 MB without it and 1.21 MB with it.
3. Never switch off USB's start or the way back after crashes: without them only a person holding the board can
   get it out of a broken firmware.
4. A library you do not call costs nothing (samples, microphone, Wi-Fi, 203 Link): the linker leaves it out. There is
   nothing to switch off.

A switch is a line in your project's `sdkconfig.defaults`, for example `CONFIG_CARDENZA_HAL_PRESENCE=n`. An existing
`sdkconfig` wins over it: change the option there too (`idf.py menuconfig`, CardenzaHAL), or delete the generated
`sdkconfig` and build again.

**The numbers.** KB of the image (flash) and of static internal RAM. Unless a line says otherwise they are read from
the link map of an example with the defaults and presence off (ESP-IDF 5.3.5, its default optimization `-Og`,
2026-12-28; the chip's identity came after it). They say what is large and what is small; your build differs by some percent. A board has 6.56 MB for a
firmware and about 300 KB of internal RAM at `app_main`, so **internal RAM is what usually runs out first**.

## On by default, can be left out

| Feature | What the user gets | Flash | Internal RAM | Leave it out with | What is lost then |
| --- | --- | --- | --- | --- | --- |
| **Community presence** (`net/presence.h`) | While your firmware runs, on a board bound to an account and with Wi-Fi: the website shows the device online, firmware sent from the website arrives, screenshots upload at once, the clock is set | **610** | **20 to 23** static, an 8 KB task, and about 30 to 38 more while Wi-Fi is up | `CONFIG_CARDENZA_HAL_PRESENCE=n`; at run time `Presence::Enable(false)` | The website says this firmware cannot be online. Sending still works with the Launcher open, and by USB cable in any firmware. Screenshots wait on the card and upload from the Launcher. They are named `shot-0001_…` instead of by date, unless your firmware sets the clock |
| **System menu** (`system/menu.h`): HOME | Back to the Launcher, restart, turn off, the board's settings | 21, and 20 for drawing and letters shared with screenshots | 0.4, and a 5 KB task shared with screenshots | `CONFIG_CARDENZA_HAL_SYSTEM_MENU=n` | The way out every user knows. **Keep it** in every firmware you give to people |
| **Screenshots** (`screenshot/screenshot.h`): HOME + space | A picture of the screen on the card | 9, and about 6 for the two features' key logic | 0.3; 97 KB for a moment while a shot is taken, PSRAM first | `CONFIG_CARDENZA_HAL_SCREENSHOT=n` | The same keys do nothing in your firmware. **Keep it**: it works the same everywhere |
| **Development channel** ([`usb-dev.md`](usb-dev.md)): `203cli board` | For you more than for the user: the last crash, memory, files, keys and screenshots from a computer, without a person at the board; the website reads screenshots over the cable with it | 15 to 20 | 0.1 to 0.4; a 6 KB task only while asked | `CONFIG_CARDENZA_HAL_USB_DEV=n` | You and your agent lose the tools that find a fault on the board |
| **USB audio** | The computer records the firmware and plays to it | 5 | 4 | `CONFIG_CARDENZA_HAL_USB_AUDIO=n` | No sound over USB. A good one to drop in a firmware without sound |
| **USB MIDI** | Notes to and from a computer | 1.3 | 0.8 | `CONFIG_CARDENZA_HAL_USB_MIDI=n` | MIDI. Small: no reason to drop it for space |
| **USB HID** | Keyboard, media keys, gamepad | 3 | 0.3 | `CONFIG_CARDENZA_HAL_USB_HID=n` | The same |
| **WebUSB** | The website finds the device without a driver | 2 | 1 | `CONFIG_CARDENZA_HAL_USB_WEBUSB=n` | The website's easiest way to the device |
| **USB starts by itself** | The website and `203cli` find and flash the board whatever your firmware does | USB itself: 38 with the classes above | 11 with them, and a 4 KB task | `CONFIG_CARDENZA_HAL_USB_AUTOSTART=n` | **Keep it on.** Choose other classes with `USB::Init(config)` instead |
| **Back to the Launcher after crashes** | Three crashes within 15 s of the start, and the board opens the Launcher instead of your firmware | 0.3 | nearly none | `CONFIG_CARDENZA_HAL_CRASH_LOOP_LAUNCHER=n` | **Keep it on** |

MIDI, HID and WebUSB each carry the channel a computer recognises the board by. With all three off the HAL adds a USB
serial port in their place.

## Off by default, can be added

| Feature | What it is for | Cost | Add it with |
| --- | --- | --- | --- |
| **USB drive** (`usb/drive.h`) | The SD card as a disk on the computer | 4 KB of internal RAM; a 6 KB task while the card is lent | `CONFIG_CARDENZA_HAL_USB_DRIVE=y`, then `USB::Drive::Share()` |
| **Screen stream** (`usb/camera.h`) | The screen, pixel for pixel, for tutorials and streaming | nothing until a computer opens it; then 130 KB of PSRAM and a 3.5 KB task | `CONFIG_CARDENZA_HAL_USB_CAMERA=y`, then `USB::Camera::Enable(true)` |
| **USB network** (`usb/network.h`) | The board as a network adapter | about 7 KB of internal RAM, 3 KB of flash and, when nothing else uses it, lwIP (about 70 KB of flash) | `CONFIG_CARDENZA_HAL_USB_NETWORK=y`, then `USB::Network::Start` |
| **USB serial port** | The console as a serial port | 2 KB of internal RAM and two USB endpoints | `CONFIG_CARDENZA_HAL_USB_SERIAL=y` |
| **HOME's task in PSRAM** | 5 KB of internal RAM back | none; read the option's help first (nothing it calls may write the flash) | `CONFIG_CARDENZA_HAL_SYSTEM_MENU_PSRAM_STACK=y` with `CONFIG_SPIRAM_ALLOW_STACK_EXTERNAL_MEMORY=y` |

The drive, the stream and the network take a USB endpoint from a class that gives way ([`usb/usb.h`](../usb/usb.h)
says which): do not add all of them at once.

## Costs nothing until you call it

| Library | What it does | When you use it |
| --- | --- | --- |
| **Samples** (`sample/sample.h`) | Reads WAV, AIFF, FLAC, MP3, Ogg Vorbis | 28 KB of flash for WAV and AIFF. Each of the others is left out with its option when you do not want it: `CONFIG_CARDENZA_HAL_SAMPLE_FLAC=n` (61 to 77 KB), `…_MP3=n` (27 to 29 KB), `…_VORBIS=n` (35 to 38 KB) |
| **Wi-Fi and HTTPS** (`net/net.h`) | Your own requests over the Launcher's network | The same 610 KB as presence, once for both |
| **203 Link, ESP-NOW** (`net/link.h`, `net/now.h`) | Boards talk and play in step, without a router | About 354 KB of flash and 20 KB of internal RAM by itself, 15 KB and 0.7 KB beside Wi-Fi; 22 KB more internal RAM while started |
| **Microphone** (`mic/mic.h`) | Recording | Not measured; it shares a pin with the speaker, which is silent meanwhile |
| **Output level** (`audio/level.h`, `audio/limiter.h`) | How loud to play, a meter, a limiter | Headers only. Every firmware that makes sound should read [LEVELS.md](LEVELS.md) |
| **Files on the card** (`storage/files.h`, `settings_file.h`, `save_slots.h`) | Files that survive the power going, settings, saves | Not measured; a 5 KB task while it writes in the background |

## Always there

`CardenzaHAL::Init()` starts these in every firmware and there is no option for them; most of each is ESP-IDF's driver.
Together with the chip's own system they are what a firmware needs to be one.

| Part | Flash | Internal RAM |
| --- | --- | --- |
| Screen (`display`) with the SPI and panel drivers | 26 | 8.4 |
| SD card (`storage`) with FAT and the card's driver | 44 | 0.5 |
| Keyboard and key lights (`keyboard`) | 8 | 0.4, and a 3 KB task |
| Sound output and volume (`audio`) with the I2S driver | 11 | 0.4 |
| Infrared sender (`ir`) with its driver | 9 | 2.4 |
| The board's settings and the chip's identity (`system`, `chip`) with the I2C driver | 18 | 1 |

A firmware may start single modules instead of calling `Init()`, but then it also has no menu, no screenshots, no USB
by itself and no way back after crashes. Do not do that to save space.

## Which to choose

| Your firmware | Do this |
| --- | --- |
| Anything new | The defaults |
| Real-time sound, an emulator, anything short of internal RAM | Presence off. Then HOME's task in PSRAM. CardenzaSynth does both |
| Goes online with the HAL's `net/net.h` | Presence may stay: Wi-Fi is in the image anyway, and the two share one connection |
| Runs Wi-Fi with its own ESP-IDF code | Presence off: two owners of the radio do not work |
| No sound at all | USB audio off |
| Plays samples | Leave out the formats you do not offer |
| The image is too large for the board | Presence off, then the sample formats, then `CONFIG_COMPILER_OPTIMIZATION_SIZE=y` |

After a change look at what it brought: `idf.py size` and `idf.py size-components` for the image,
`203cli board memory` for the board while your firmware runs.

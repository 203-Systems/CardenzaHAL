# The chip: who a device is and what it is made of

[`chip/chip.h`](../chip/chip.h), since 2026-12-28 (the user: "我们的HAL里面应该把获取芯片相关的信息给它完善好，比如说我们的UUID等等，这些机器自己配置的信息，要完整完善好。而且确保它是一个底层。").
[中文](CHIP.zh-CN.md)

Everything a board can say about itself, in one place: its ID, its addresses, the chip's part and revision, the
flash and the PSRAM, what its eFuses lock, why it started, how fast and how warm it runs.

```cpp
#include "chip/chip.h"

const CardenzaHAL::Chip::Info& chip = CardenzaHAL::Chip::Get();
char id[CardenzaHAL::Chip::kIdTextBytes];
CardenzaHAL::Chip::IdText(chip.id, id);                 // "cde06831-1142-5590-0102-030405060708"
printf("%s, %s, %u MB flash, %u MB PSRAM\n", id, chip.part, chip.flashBytes >> 20, chip.psramBytes >> 20);
```

`CardenzaHAL::Init` reads it first, once; after that `Get()` only returns it, from any task. A firmware that calls
`Get()` before `Init` does it from a task whose stack is in internal RAM (`app_main` is one): the first read asks the
flash chip, with the cache off.

## Who it is

| | What | Use it for |
| --- | --- | --- |
| `id` (128 bits) | the chip's own unique ID, burnt by Espressif (eFuse `OPTIONAL_UNIQUE_ID`). `IdText` writes it as a UUID is written; no bit is changed, so it carries no UUID version. On a chip that has none burnt it is ten zero bytes and the MAC (`idFromChip` is false) | telling devices apart in a firmware: a file or settings made for one device |
| `mac` | the factory's MAC address (eFuse). `MacText` writes it as the USB serial number is written | matching what a computer sees: the USB serial number, `chip.mac` of `203cli board info`, the ROM's download mode and the 203 Launcher all show it |
| `flashUniqueId` | the flash chip's own number, 0 when it has none ESP-IDF can read | which flash chip is on the board: a repaired board keeps `id` and changes this |

All three stay the same under every firmware, after erasing the flash and in every USB mode. What the radio sends is
`Address(Network::WifiStation, mac)` and its relatives: the MAC with ESP-IDF's offsets, or whatever a firmware set with
`esp_base_mac_addr_set`.

An ID names one person's device for good. Do not send it anywhere without telling the user, and do not use it as a
password: every firmware on the board, and every computer it is plugged into, can read it.

## What it is made of

| | |
| --- | --- |
| `part` | the chip's name as sold: `ESP32-S3R2` on a Cardenza |
| `revisionMajor`, `revisionMinor`; `calibrationMajor`, `calibrationMinor` | the silicon's revision; the version of its factory calibration |
| `cores`, `wifi`, `bluetooth` | |
| `flashBytes` | the flash as the firmware sees it: what the image's header declares, so 8 MB on a board flashed with Launcher 0.3.3 or earlier |
| `flashChipBytes` | the flash as the chip itself says: 16 MB on every Cardenza |
| `flashId`, `FlashMaker(flashId)` | the flash chip's JEDEC ID and who made it |
| `psramBytes` | the PSRAM that is running; 0 with PSRAM off in the firmware |
| `packageFlashBytes`, `packagePsramBytes` | the memory inside the chip's package, whatever the firmware uses |

`secureBoot`, `flashEncrypted`, `downloadMode` and `usbJtag` say what the eFuses lock. A Cardenza has none locked: the
first two false, the last two true. A board with `downloadMode` false can no longer be flashed over USB.

## Now

- `CpuMhz()`.
- `Temperature(celsius)`: the chip's own temperature, some 10 to 20 degrees above the room's, right to a few degrees.
  It takes the sensor, reads it and gives it back (about 3 ms); false while another driver has the sensor.
- `ResetName(esp_reset_reason())` and `WakeupName(esp_sleep_get_wakeup_cause())`: why the board started, in the words of
  the development channel ([usb-dev.md](usb-dev.md)).

What a firmware is (its name, version, build) is not the chip's: `esp_app_get_description()`, and
[`cmake/firmware_info.cmake`](../cmake/firmware_info.cmake).

## The lowest layer

`chip/` uses ESP-IDF and nothing else of the HAL, and every other module that needs one of these facts asks it: the USB
serial number, the system menu's About, the development channel's `INFO`, ESP-NOW, the USB network. So a device has one
identity everywhere. `tests/chip_layer_test.py` keeps both: it fails when a file in `chip/` includes another module, and
when another module reads the MAC, the eFuses or the flash's size itself. `chip/text.h` (how the facts are written, what
the codes mean) has no ESP-IDF either: host tools and simulators may use it.

In the [web simulator](../README.md#web-simulator) the chip is a Cardenza's with the simulator's address and no ID of its
own.

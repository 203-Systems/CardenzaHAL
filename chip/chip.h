#pragma once

#include <cstdint>

#include <esp_sleep.h>
#include <esp_system.h>

#include "chip/text.h"

// The chip and the board's memory: who this device is, what it is made of, how it is locked, why it started.
// docs/CHIP.md. The HAL's lowest layer: only ESP-IDF below it, no other module of the HAL (tests/chip_layer_test.py
// refuses one); every module that needs one of these facts asks here, so a device has one identity everywhere.

namespace CardenzaHAL::Chip {

// What never changes while a firmware runs. Read once, by CardenzaHAL::Init before anything else.
struct Info
{
    // ---- Who it is. The same under every firmware, after erasing the flash and in every USB mode.
    uint8_t id[16];     // the device's ID: the chip's own 128-bit unique ID (eFuse), or made of the MAC (MakeId)
    bool idFromChip;    // false: this chip has none burnt, `id` is ten zero bytes and the MAC
    uint8_t mac[6];     // the factory's MAC (eFuse): the USB serial number
    // ---- The chip.
    char part[kPartBytes];     // "ESP32-S3R2"
    uint8_t revisionMajor;     // 0 and 2: v0.2
    uint8_t revisionMinor;
    uint8_t calibrationMajor;  // the eFuse block's version: 1 and up has the ADC's and the sensor's calibration
    uint8_t calibrationMinor;
    uint8_t cores;
    bool wifi, bluetooth;
    // ---- Its memory.
    uint32_t flashBytes;       // what the firmware's image header says, as ESP-IDF uses it
    uint32_t flashChipBytes;   // what the flash chip itself says; 0: it does not
    uint32_t flashId;          // its JEDEC ID (FlashMaker); 0: not read
    uint64_t flashUniqueId;    // its own serial number; 0: the chip has none ESP-IDF can read
    uint32_t psramBytes;       // what is running, 0 with PSRAM off in the firmware
    uint32_t packageFlashBytes, packagePsramBytes;  // in the chip's own package (0: none, or outside)
    // ---- What its eFuses lock (for good).
    bool secureBoot;       // it starts signed images only
    bool flashEncrypted;
    bool downloadMode;     // false: the ROM's download mode is off, the board cannot be flashed over USB
    bool usbJtag;          // false: no debugging over USB
};
const Info& Get();

// ---- Addresses on a network. The MAC with ESP-IDF's offsets, or what a firmware set with
// esp_base_mac_addr_set: what the radio really sends, where Info::mac is the factory's.
enum class Network : uint8_t { WifiStation, WifiAccessPoint, Bluetooth, Ethernet /* USB network */ };
bool Address(Network network, uint8_t mac[6]);

// ---- Why it started. The words are the development channel's (docs/usb-dev.md, "reset" and "wakeup").
const char* ResetName(esp_reset_reason_t reason);           // "power-on", "software", "panic", "brownout" ...
const char* WakeupName(esp_sleep_wakeup_cause_t cause);     // "ext0", "timer" ..., "other"

// ---- Now.
uint32_t CpuMhz();
// The chip's own temperature (not the room's: some 10 to 20 degrees above it), within a few degrees; false when
// another driver has the sensor. Takes about 3 ms and gives everything back. Any task, never an interrupt.
bool Temperature(float& celsius);

}  // namespace CardenzaHAL::Chip

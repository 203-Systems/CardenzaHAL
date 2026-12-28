#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>

// How the chip's facts are written and what its codes mean (chip/chip.h). Pure: no ESP-IDF, for simulators,
// host tools and tests. Nothing else of the HAL is included here or in chip.h: this is its lowest layer.

namespace CardenzaHAL::Chip {

inline constexpr std::size_t kMacTextBytes = 18;  // "70:AF:09:BC:E3:FC"
inline constexpr std::size_t kIdTextBytes = 37;   // "01234567-89ab-cdef-0123-456789abcdef"
inline constexpr std::size_t kPartBytes = 20;     // "ESP32-S3FH4R2"

// Upper case with colons: also the USB serial number (usb/usb_logic.h), the same the ROM's download mode and
// the 203 Launcher show, so a computer knows the board whatever runs on it. Never change it.
inline void MacText(const uint8_t mac[6], char out[kMacTextBytes])
{
    static constexpr char kDigits[] = "0123456789ABCDEF";
    for (int index = 0; index < 6; ++index)
    {
        out[3 * index] = kDigits[mac[index] >> 4];
        out[3 * index + 1] = kDigits[mac[index] & 15];
        out[3 * index + 2] = index == 5 ? '\0' : ':';
    }
}

// The 16 bytes in the order they are in, written as a UUID is (8-4-4-4-12, lower case). No bit is changed for
// a UUID version: what is written is the number in the chip.
inline void IdText(const uint8_t id[16], char out[kIdTextBytes])
{
    static constexpr char kDigits[] = "0123456789abcdef";
    std::size_t at = 0;
    for (int index = 0; index < 16; ++index)
    {
        if (index == 4 || index == 6 || index == 8 || index == 10) out[at++] = '-';
        out[at++] = kDigits[id[index] >> 4];
        out[at++] = kDigits[id[index] & 15];
    }
    out[at] = '\0';
}

// The device's id (Info::id): the chip's 128-bit unique ID, or, on a chip whose factory burnt none (all zeros),
// ten zero bytes and the MAC, which is as unique. True for the chip's own ID.
inline bool MakeId(const uint8_t unique[16], const uint8_t mac[6], uint8_t id[16])
{
    bool burnt = false;
    for (int index = 0; index < 16; ++index) burnt = burnt || unique[index] != 0;
    for (int index = 0; index < 16; ++index) id[index] = burnt ? unique[index] : index < 10 ? 0 : mac[index - 10];
    return burnt;
}

// What the ESP32-S3's eFuses say of the memory in its package (ESP-IDF, esp_efuse_table.csv).
inline constexpr uint32_t PackageFlashBytes(unsigned capacity)
{
    return capacity == 1 ? 8u << 20 : capacity == 2 ? 4u << 20 : 0;
}
inline constexpr uint32_t PackagePsramBytes(unsigned capacity)
{
    return capacity == 1 ? 8u << 20 : capacity == 2 ? 2u << 20 : capacity == 3 ? 16u << 20 : capacity == 4 ? 4u << 20 : 0;
}

// The part's name as Espressif sells it: "ESP32-S3R2", "ESP32-S3FN8", "ESP32-S3FH4R2", "ESP32-S3R16V" (V: its
// PSRAM runs on 1.8 V). `package`: the eFuse's PKG_VERSION.
inline void PartName(unsigned package, uint32_t flashInPackage, uint32_t psramInPackage, bool psram18V, char out[kPartBytes])
{
    if (package == 1)
    {
        std::snprintf(out, kPartBytes, "ESP32-S3-PICO-1");
        return;
    }
    char flash[4] = "", psram[6] = "";
    if (flashInPackage == 8u << 20) std::snprintf(flash, sizeof(flash), "FN8");
    if (flashInPackage == 4u << 20) std::snprintf(flash, sizeof(flash), "FH4");
    if (psramInPackage != 0) std::snprintf(psram, sizeof(psram), "R%u%s", static_cast<unsigned>(psramInPackage >> 20) & 31u, psram18V ? "V" : "");
    std::snprintf(out, kPartBytes, "ESP32-S3%s%s", flash, psram);
}

// Who made a flash chip: the first byte of its JEDEC ID (0xEF4018: Winbond, 16 MB). nullptr: not one we know.
inline constexpr const char* FlashMaker(uint32_t jedecId)
{
    switch (jedecId >> 16 & 0xFF)
    {
        case 0x0B: return "XTX";
        case 0x20: return "XMC";
        case 0x5E: return "Zbit";
        case 0x68: return "Boya";
        case 0x85: return "Puya";
        case 0x9D: return "ISSI";
        case 0xA1: return "Fudan";
        case 0xC2: return "Macronix";
        case 0xC8: return "GigaDevice";
        case 0xCD: return "TH";
        case 0xEF: return "Winbond";
        default: return nullptr;
    }
}

}  // namespace CardenzaHAL::Chip

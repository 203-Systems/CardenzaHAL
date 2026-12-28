#pragma once
// The part of ESP-IDF chip/chip.cpp uses, for tests/chip_test.cpp: a chip whose eFuses and flash say what a test
// wants. The include names are generated shims (tests/CMakeLists.txt).
#include <cstddef>
#include <cstdint>
#include <cstring>

#define CONFIG_SPIRAM 1

using esp_err_t = int;
#define ESP_OK 0
#define ESP_FAIL (-1)
#define ESP_ERR_NOT_SUPPORTED 0x106

namespace FakeChip {
struct State
{
    uint8_t unique[16] = {0xCD, 0xE0, 0x68, 0x31, 0x11, 0x42, 0x55, 0x90, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08};
    uint8_t mac[6] = {0x70, 0xAF, 0x09, 0xBC, 0xE3, 0xFC};
    uint32_t package = 0, flashCap = 0, psramCap = 2, psramVendor = 1, blockMajor = 1, blockMinor = 3;
    uint32_t secureBoot = 0, cryptCount = 0, noDownload = 0, noUsbJtag = 0;
    bool uniqueReadable = true;
    uint32_t flashSize = 16u << 20, flashPhysical = 16u << 20, jedec = 0xEF4018;
    bool flashNumbered = true;
    uint64_t flashNumber = 0x0123456789ABCDEFull;
    int numberReads = 0;
    bool psram = true;
    bool sensorBusy = false;
    int sensors = 0;  // installed now
};
inline State state;
}  // namespace FakeChip

// ---- eFuses: a descriptor is only its bits and where the test keeps the value.
struct esp_efuse_desc_t { int bits; const void* value; };
#define FAKE_FUSE(name, bits, member)                                            \
    inline const esp_efuse_desc_t name##_entry{bits, &FakeChip::state.member};   \
    inline const esp_efuse_desc_t* name[] = {&name##_entry, nullptr}
FAKE_FUSE(ESP_EFUSE_OPTIONAL_UNIQUE_ID, 128, unique);
FAKE_FUSE(ESP_EFUSE_PKG_VERSION, 3, package);
FAKE_FUSE(ESP_EFUSE_FLASH_CAP, 3, flashCap);
FAKE_FUSE(ESP_EFUSE_PSRAM_CAP, 2, psramCap);
FAKE_FUSE(ESP_EFUSE_PSRAM_VENDOR, 2, psramVendor);
FAKE_FUSE(ESP_EFUSE_BLK_VERSION_MAJOR, 2, blockMajor);
FAKE_FUSE(ESP_EFUSE_BLK_VERSION_MINOR, 3, blockMinor);
FAKE_FUSE(ESP_EFUSE_SECURE_BOOT_EN, 1, secureBoot);
FAKE_FUSE(ESP_EFUSE_SPI_BOOT_CRYPT_CNT, 3, cryptCount);
FAKE_FUSE(ESP_EFUSE_DIS_DOWNLOAD_MODE, 1, noDownload);
FAKE_FUSE(ESP_EFUSE_DIS_USB_JTAG, 1, noUsbJtag);
inline int esp_efuse_get_field_size(const esp_efuse_desc_t* field[]) { return field[0]->bits; }
inline esp_err_t esp_efuse_read_field_blob(const esp_efuse_desc_t* field[], void* out, std::size_t bits)
{
    if (field[0]->bits == 128 && !FakeChip::state.uniqueReadable) return ESP_FAIL;
    std::memcpy(out, field[0]->value, (bits + 7) / 8);
    return ESP_OK;
}
inline esp_err_t esp_efuse_mac_get_default(uint8_t* mac) { std::memcpy(mac, FakeChip::state.mac, 6); return ESP_OK; }

// ---- esp_mac.h: ESP-IDF's offsets with four universal addresses.
enum esp_mac_type_t { ESP_MAC_WIFI_STA, ESP_MAC_WIFI_SOFTAP, ESP_MAC_BT, ESP_MAC_ETH };
inline esp_err_t esp_read_mac(uint8_t* mac, esp_mac_type_t type)
{
    std::memcpy(mac, FakeChip::state.mac, 6);
    mac[5] = static_cast<uint8_t>(mac[5] + type);
    return ESP_OK;
}

// ---- esp_chip_info.h, esp_rom_sys.h, esp_psram.h
#define CHIP_FEATURE_WIFI_BGN (1u << 1)
#define CHIP_FEATURE_BLE (1u << 4)
struct esp_chip_info_t { int model; uint32_t features; uint16_t revision; uint8_t cores; };
inline void esp_chip_info(esp_chip_info_t* out) { *out = {9, CHIP_FEATURE_WIFI_BGN | CHIP_FEATURE_BLE, 2, 2}; }
inline uint32_t esp_rom_get_cpu_ticks_per_us() { return 240; }
inline bool esp_psram_is_initialized() { return FakeChip::state.psram; }
inline std::size_t esp_psram_get_size() { return 2u << 20; }

// ---- esp_flash.h, spi_flash_chip_driver.h
struct esp_flash_t;
#define SPI_FLASH_CHIP_CAP_UNIQUE_ID (1u << 2)
struct spi_flash_chip_t { uint32_t (*get_chip_caps)(esp_flash_t*); };
struct esp_flash_t { const spi_flash_chip_t* chip_drv; };
inline const spi_flash_chip_t fakeFlashDriver{[](esp_flash_t*) -> uint32_t { return FakeChip::state.flashNumbered ? SPI_FLASH_CHIP_CAP_UNIQUE_ID : 0u; }};
inline esp_flash_t fakeFlash{&fakeFlashDriver};
inline esp_flash_t* esp_flash_default_chip = &fakeFlash;
inline esp_err_t esp_flash_get_size(esp_flash_t*, uint32_t* out) { *out = FakeChip::state.flashSize; return ESP_OK; }
inline esp_err_t esp_flash_get_physical_size(esp_flash_t*, uint32_t* out)
{
    *out = 0xBAD;
    if (FakeChip::state.flashPhysical == 0) return ESP_FAIL;
    *out = FakeChip::state.flashPhysical;
    return ESP_OK;
}
inline esp_err_t esp_flash_read_id(esp_flash_t*, uint32_t* out) { *out = FakeChip::state.jedec; return ESP_OK; }
inline esp_err_t esp_flash_read_unique_chip_id(esp_flash_t*, uint64_t* out)
{
    ++FakeChip::state.numberReads;
    if (!FakeChip::state.flashNumbered) return ESP_ERR_NOT_SUPPORTED;
    *out = FakeChip::state.flashNumber;
    return ESP_OK;
}

// ---- esp_system.h, esp_sleep.h
enum esp_reset_reason_t { ESP_RST_UNKNOWN, ESP_RST_POWERON, ESP_RST_EXT, ESP_RST_SW, ESP_RST_PANIC, ESP_RST_INT_WDT, ESP_RST_TASK_WDT,
    ESP_RST_WDT, ESP_RST_DEEPSLEEP, ESP_RST_BROWNOUT, ESP_RST_SDIO, ESP_RST_USB, ESP_RST_JTAG, ESP_RST_EFUSE, ESP_RST_PWR_GLITCH,
    ESP_RST_CPU_LOCKUP };
enum esp_sleep_wakeup_cause_t { ESP_SLEEP_WAKEUP_UNDEFINED, ESP_SLEEP_WAKEUP_ALL, ESP_SLEEP_WAKEUP_EXT0, ESP_SLEEP_WAKEUP_EXT1,
    ESP_SLEEP_WAKEUP_TIMER, ESP_SLEEP_WAKEUP_TOUCHPAD, ESP_SLEEP_WAKEUP_ULP, ESP_SLEEP_WAKEUP_GPIO, ESP_SLEEP_WAKEUP_UART };

// ---- driver/temperature_sensor.h
struct temperature_sensor_config_t { int range_min, range_max, clk_src; };
#define TEMPERATURE_SENSOR_CLK_SRC_DEFAULT 1
using temperature_sensor_handle_t = int*;
inline esp_err_t temperature_sensor_install(const temperature_sensor_config_t* config, temperature_sensor_handle_t* out)
{
    if (FakeChip::state.sensorBusy || config->range_min != -10 || config->range_max != 80) return ESP_FAIL;
    *out = &FakeChip::state.sensors;
    ++FakeChip::state.sensors;
    return ESP_OK;
}
inline esp_err_t temperature_sensor_uninstall(temperature_sensor_handle_t sensor) { --*sensor; return ESP_OK; }
inline esp_err_t temperature_sensor_enable(temperature_sensor_handle_t) { return ESP_OK; }
inline esp_err_t temperature_sensor_disable(temperature_sensor_handle_t) { return ESP_OK; }
inline esp_err_t temperature_sensor_get_celsius(temperature_sensor_handle_t, float* out) { *out = 41.5f; return ESP_OK; }

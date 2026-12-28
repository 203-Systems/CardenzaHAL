#include "chip/chip.h"

#include <cstring>
#include <mutex>

#include <driver/temperature_sensor.h>
#include <esp_chip_info.h>
#include <esp_efuse.h>
#include <esp_efuse_table.h>
#include <esp_flash.h>
#include <esp_mac.h>
#include <esp_psram.h>
#include <esp_rom_sys.h>
#include <sdkconfig.h>
#include <spi_flash_chip_driver.h>

namespace CardenzaHAL::Chip {

namespace {

// An eFuse field of up to 32 bits; 0 when it cannot be read.
uint32_t Fuse(const esp_efuse_desc_t* field[])
{
    uint32_t value = 0;
    const int bits = esp_efuse_get_field_size(field);
    if (bits <= 0 || bits > 32 || esp_efuse_read_field_blob(field, &value, bits) != ESP_OK) return 0;
    return value;
}

Info Read()
{
    Info info = {};
    uint8_t unique[16] = {};
    if (esp_efuse_read_field_blob(ESP_EFUSE_OPTIONAL_UNIQUE_ID, unique, 128) != ESP_OK) std::memset(unique, 0, sizeof(unique));
    esp_efuse_mac_get_default(info.mac);
    info.idFromChip = MakeId(unique, info.mac, info.id);

    esp_chip_info_t chip = {};
    esp_chip_info(&chip);
    info.revisionMajor = static_cast<uint8_t>(chip.revision / 100);
    info.revisionMinor = static_cast<uint8_t>(chip.revision % 100);
    info.cores = chip.cores;
    info.wifi = (chip.features & CHIP_FEATURE_WIFI_BGN) != 0;
    info.bluetooth = (chip.features & CHIP_FEATURE_BLE) != 0;
    info.calibrationMajor = static_cast<uint8_t>(Fuse(ESP_EFUSE_BLK_VERSION_MAJOR));
    info.calibrationMinor = static_cast<uint8_t>(Fuse(ESP_EFUSE_BLK_VERSION_MINOR));
    info.packageFlashBytes = PackageFlashBytes(Fuse(ESP_EFUSE_FLASH_CAP));
    info.packagePsramBytes = PackagePsramBytes(Fuse(ESP_EFUSE_PSRAM_CAP));
    PartName(Fuse(ESP_EFUSE_PKG_VERSION), info.packageFlashBytes, info.packagePsramBytes, Fuse(ESP_EFUSE_PSRAM_VENDOR) == 2, info.part);

    // These ask the flash chip itself, with the cache off: from a task whose stack is in internal RAM.
    esp_flash_t* const flash = esp_flash_default_chip;
    if (esp_flash_get_size(flash, &info.flashBytes) != ESP_OK) info.flashBytes = 0;
    if (esp_flash_get_physical_size(flash, &info.flashChipBytes) != ESP_OK) info.flashChipBytes = 0;
    if (esp_flash_read_id(flash, &info.flashId) != ESP_OK) info.flashId = 0;
    // Asked first whether it can: ESP-IDF logs an error at every start otherwise.
    const bool numbered = flash != nullptr && flash->chip_drv != nullptr && flash->chip_drv->get_chip_caps != nullptr &&
                          (flash->chip_drv->get_chip_caps(flash) & SPI_FLASH_CHIP_CAP_UNIQUE_ID) != 0;
    if (!numbered || esp_flash_read_unique_chip_id(flash, &info.flashUniqueId) != ESP_OK) info.flashUniqueId = 0;
#if CONFIG_SPIRAM
    if (esp_psram_is_initialized()) info.psramBytes = static_cast<uint32_t>(esp_psram_get_size());
#endif

    info.secureBoot = Fuse(ESP_EFUSE_SECURE_BOOT_EN) != 0;
    info.flashEncrypted = (__builtin_popcount(Fuse(ESP_EFUSE_SPI_BOOT_CRYPT_CNT)) & 1) != 0;  // an odd number of bits: on
    info.downloadMode = Fuse(ESP_EFUSE_DIS_DOWNLOAD_MODE) == 0;
    info.usbJtag = Fuse(ESP_EFUSE_DIS_USB_JTAG) == 0;
    return info;
}

}  // namespace

const Info& Get()
{
    static const Info info = Read();
    return info;
}

bool Address(Network network, uint8_t mac[6])
{
    esp_mac_type_t type = ESP_MAC_WIFI_STA;
    if (network == Network::WifiAccessPoint) type = ESP_MAC_WIFI_SOFTAP;
    if (network == Network::Bluetooth) type = ESP_MAC_BT;
    if (network == Network::Ethernet) type = ESP_MAC_ETH;
    return esp_read_mac(mac, type) == ESP_OK;
}

const char* ResetName(esp_reset_reason_t reason)
{
    switch (reason)
    {
        case ESP_RST_POWERON: return "power-on";
        case ESP_RST_EXT: return "external";
        case ESP_RST_SW: return "software";
        case ESP_RST_PANIC: return "panic";
        case ESP_RST_INT_WDT: return "interrupt-watchdog";
        case ESP_RST_TASK_WDT: return "task-watchdog";
        case ESP_RST_WDT: return "watchdog";
        case ESP_RST_DEEPSLEEP: return "deep-sleep";
        case ESP_RST_BROWNOUT: return "brownout";
        case ESP_RST_SDIO: return "sdio";
        case ESP_RST_USB: return "usb";
        case ESP_RST_JTAG: return "jtag";
        case ESP_RST_EFUSE: return "efuse";
        case ESP_RST_PWR_GLITCH: return "power-glitch";
        case ESP_RST_CPU_LOCKUP: return "cpu-lockup";
        default: return "unknown";
    }
}

const char* WakeupName(esp_sleep_wakeup_cause_t cause)
{
    switch (cause)
    {
        case ESP_SLEEP_WAKEUP_EXT0: return "ext0";
        case ESP_SLEEP_WAKEUP_EXT1: return "ext1";
        case ESP_SLEEP_WAKEUP_TIMER: return "timer";
        case ESP_SLEEP_WAKEUP_TOUCHPAD: return "touchpad";
        case ESP_SLEEP_WAKEUP_ULP: return "ulp";
        case ESP_SLEEP_WAKEUP_GPIO: return "gpio";
        case ESP_SLEEP_WAKEUP_UART: return "uart";
        default: return "other";
    }
}

uint32_t CpuMhz() { return esp_rom_get_cpu_ticks_per_us(); }

bool Temperature(float& celsius)
{
    static std::mutex mutex;
    std::lock_guard<std::mutex> lock(mutex);
    temperature_sensor_config_t config = {};
    config.range_min = -10;  // the sensor's middle range: the most accurate, and all a running board meets
    config.range_max = 80;
    config.clk_src = TEMPERATURE_SENSOR_CLK_SRC_DEFAULT;
    temperature_sensor_handle_t sensor = nullptr;
    if (temperature_sensor_install(&config, &sensor) != ESP_OK) return false;
    bool ok = temperature_sensor_enable(sensor) == ESP_OK;
    if (ok)
    {
        ok = temperature_sensor_get_celsius(sensor, &celsius) == ESP_OK;
        (void)temperature_sensor_disable(sensor);
    }
    (void)temperature_sensor_uninstall(sensor);
    return ok;
}

}  // namespace CardenzaHAL::Chip

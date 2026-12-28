// The chip (chip/chip.h) on the web target: a Cardenza's, with the simulator's address (web/src/esp/esp_misc.cpp) and
// no ID of its own, so nobody takes a page for a device: Info::id is made of that address.
#include "chip/chip.h"

#include <cstdio>

#include "esp_mac.h"

namespace CardenzaHAL::Chip {

const Info& Get()
{
    static const Info info = [] {
        Info made = {};
        const uint8_t none[16] = {};
        esp_efuse_mac_get_default(made.mac);
        made.idFromChip = MakeId(none, made.mac, made.id);
        made.revisionMinor = 2;
        made.cores = 2;
        made.wifi = made.bluetooth = true;
        made.flashBytes = made.flashChipBytes = 16u << 20;
        made.psramBytes = made.packagePsramBytes = 2u << 20;
        PartName(0, 0, made.packagePsramBytes, false, made.part);
        made.downloadMode = made.usbJtag = true;
        return made;
    }();
    return info;
}

bool Address(Network network, uint8_t mac[6])
{
    const esp_mac_type_t type = network == Network::WifiAccessPoint ? ESP_MAC_WIFI_SOFTAP : network == Network::Bluetooth ? ESP_MAC_BT
                                : network == Network::Ethernet ? ESP_MAC_ETH : ESP_MAC_WIFI_STA;
    return esp_read_mac(mac, type) == ESP_OK;
}

const char* ResetName(esp_reset_reason_t) { return "power-on"; }
const char* WakeupName(esp_sleep_wakeup_cause_t) { return "other"; }
uint32_t CpuMhz() { return 240; }
bool Temperature(float&) { return false; }

}  // namespace CardenzaHAL::Chip

extern "C" esp_sleep_wakeup_cause_t esp_sleep_get_wakeup_cause(void) { return ESP_SLEEP_WAKEUP_UNDEFINED; }

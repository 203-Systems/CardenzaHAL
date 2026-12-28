// chip/chip.cpp and chip/text.h: what the chip's eFuses, its flash and ESP-IDF say, told as one thing. The chip is
// chip_fakes/chip_stub.h. Get() reads once a program, so each case is a run of its own (the first argument).
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>

#include "chip/chip.h"

using namespace CardenzaHAL;
using FakeChip::state;

namespace {

std::string Id(const Chip::Info& info) { char text[Chip::kIdTextBytes]; Chip::IdText(info.id, text); return text; }
std::string Mac(const uint8_t mac[6]) { char text[Chip::kMacTextBytes]; Chip::MacText(mac, text); return text; }

void Board()
{
    const Chip::Info& info = Chip::Get();
    assert(info.idFromChip && Id(info) == "cde06831-1142-5590-0102-030405060708");
    assert(Mac(info.mac) == "70:AF:09:BC:E3:FC");  // the USB serial number: a contract with every computer
    assert(std::string(info.part) == "ESP32-S3R2" && info.revisionMajor == 0 && info.revisionMinor == 2 && info.cores == 2);
    assert(info.wifi && info.bluetooth && info.calibrationMajor == 1 && info.calibrationMinor == 3);
    assert(info.flashBytes == 16u << 20 && info.flashChipBytes == 16u << 20 && info.psramBytes == 2u << 20);
    assert(info.packageFlashBytes == 0 && info.packagePsramBytes == 2u << 20);
    assert(std::string(Chip::FlashMaker(info.flashId)) == "Winbond" && info.flashUniqueId == 0x0123456789ABCDEFull);
    assert(!info.secureBoot && !info.flashEncrypted && info.downloadMode && info.usbJtag);
    // Read once: nothing asks the flash chip again (a task with its stack in PSRAM may ask Get at any time).
    assert(&Chip::Get() == &info && state.numberReads == 1);

    uint8_t mac[6];
    assert(Chip::Address(Chip::Network::WifiStation, mac) && Mac(mac) == "70:AF:09:BC:E3:FC");
    assert(Chip::Address(Chip::Network::Ethernet, mac) && Mac(mac) == "70:AF:09:BC:E3:FF");
    assert(Chip::CpuMhz() == 240);

    float celsius = 0;
    assert(Chip::Temperature(celsius) && celsius == 41.5f && state.sensors == 0);
    state.sensorBusy = true;
    assert(!Chip::Temperature(celsius) && state.sensors == 0);

    // The words of docs/usb-dev.md.
    assert(std::string(Chip::ResetName(ESP_RST_POWERON)) == "power-on" && std::string(Chip::ResetName(ESP_RST_CPU_LOCKUP)) == "cpu-lockup");
    assert(std::string(Chip::ResetName(ESP_RST_UNKNOWN)) == "unknown");
    assert(std::string(Chip::WakeupName(ESP_SLEEP_WAKEUP_EXT0)) == "ext0" && std::string(Chip::WakeupName(ESP_SLEEP_WAKEUP_UNDEFINED)) == "other");
}

// No unique ID burnt, a flash chip without a number, everything locked, no PSRAM running.
void Bare()
{
    std::memset(state.unique, 0, sizeof(state.unique));
    state.flashNumbered = false;
    state.flashPhysical = 0;
    state.psram = false;
    state.secureBoot = 1;
    state.cryptCount = 7;
    state.noDownload = state.noUsbJtag = 1;
    const Chip::Info& info = Chip::Get();
    assert(!info.idFromChip && Id(info) == "00000000-0000-0000-0000-70af09bce3fc");
    assert(info.flashUniqueId == 0 && state.numberReads == 0);  // not asked: ESP-IDF would log an error at every start
    assert(info.flashChipBytes == 0 && info.flashBytes == 16u << 20 && info.psramBytes == 0);
    assert(info.secureBoot && info.flashEncrypted && !info.downloadMode && !info.usbJtag);
}

// eFuses that do not read; encryption switched on and off again (two bits).
void Unreadable()
{
    state.uniqueReadable = false;
    state.cryptCount = 3;
    const Chip::Info& info = Chip::Get();
    assert(!info.idFromChip && Id(info) == "00000000-0000-0000-0000-70af09bce3fc" && !info.flashEncrypted);
}

void Text()
{
    const auto part = [](unsigned package, uint32_t flash, uint32_t psram, bool v) {
        char text[Chip::kPartBytes];
        Chip::PartName(package, flash << 20, psram << 20, v, text);
        return std::string(text);
    };
    assert(part(0, 0, 0, false) == "ESP32-S3" && part(0, 8, 0, false) == "ESP32-S3FN8" && part(0, 4, 2, false) == "ESP32-S3FH4R2");
    assert(part(0, 0, 8, false) == "ESP32-S3R8" && part(0, 0, 16, true) == "ESP32-S3R16V" && part(1, 8, 8, false) == "ESP32-S3-PICO-1");
    assert(Chip::PackageFlashBytes(1) == 8u << 20 && Chip::PackageFlashBytes(2) == 4u << 20 && Chip::PackageFlashBytes(7) == 0);
    assert(Chip::PackagePsramBytes(3) == 16u << 20 && Chip::PackagePsramBytes(0) == 0);
    assert(Chip::FlashMaker(0) == nullptr && std::string(Chip::FlashMaker(0xC84018)) == "GigaDevice");
}

}  // namespace

int main(int argc, char** argv)
{
    const std::string what = argc > 1 ? argv[1] : "";
    if (what == "board") Board();
    else if (what == "bare") Bare();
    else if (what == "unreadable") Unreadable();
    else if (what == "text") Text();
    else return 2;
    std::puts("ok");
    return 0;
}

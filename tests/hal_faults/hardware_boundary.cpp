#include "esp_stub.h"
#include "chip/chip.h"
#include "system/system.h"
#include "keyboard/internal/keyboard_hardware.h"
#include "system/internal/settings_hooks.h"
#include "system/settings_logic.h"

// The chip's facts (chip/chip.cpp has its own test, chip_test.cpp).
namespace CardenzaHAL::Chip {
const Info& Get()
{
    static const Info info = {};
    return info;
}
}
namespace CardenzaHAL::System {
bool Init() { return !Fake::Bad("system"); }
i2c_master_bus_handle_t GetI2CBus() { return reinterpret_cast<void*>(1); }
bool GetFuncButton() { return false; }
void EnterDeepSleep() {}
}
// The board's settings (system/settings.cpp reads the NVS partition, which these fakes do not have): their
// defaults, nothing written. The drivers' appliers are the real ones (system/settings_appliers.cpp).
namespace CardenzaHAL::Settings {
int Get(Id id) { return detail::Defaults()[detail::Index(id)]; }
}
namespace CardenzaHAL::Settings::detail {
void Load() {}
void ApplyAfterInit() {}
}
namespace CardenzaHAL::Keyboard::detail {
portMUX_TYPE kKeyboardStateMux = portMUX_INITIALIZER_UNLOCKED;
spi_dev_t hardware;
spi_dev_t* gKeyboardLedSpiHw = &hardware;
void InitKeyboardLedSpi() {}
esp_err_t InitKeyboardLedPwm() { return Fake::Result("pwm"); }
esp_err_t SetKeyboardLedGlobalDuty(uint16_t) { return Fake::Result("pwm"); }
void GateKeyboardLeds(bool) {}
void FastWriteMask(uint64_t, uint64_t) {}
void FastWritePin(int, bool) {}
int FastReadPin(int) { return 1; }
uint64_t KeyboardOutputMask() { return 0; }
bool KeyboardScanTimerCallback(gptimer_handle_t, const gptimer_alarm_event_data_t*, void*) { return false; }
}

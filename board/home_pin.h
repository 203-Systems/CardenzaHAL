#pragma once

#include <driver/gpio.h>

#include "board/pins.h"

// GPIO0, the HOME side key, as the board wants it: an input with its pull-up (pressed reads 0). Stateless:
// System::Init sets it up, and anything that took the pin since sets it up again. ESP-IDF 5.3's SD driver
// resets every pin of a 4-bit slot it gives up, GPIO0 among them (storage/storage.cpp, usb/drive.cpp): without
// its input the key reads pressed for ever, and the Launcher's bootloader takes it for its entry key.
namespace CardenzaHAL::Board {

inline bool ConfigureHomePin()
{
    gpio_config_t config = {};
    config.pin_bit_mask = 1ULL << Pins::kHomeButton;
    config.mode = GPIO_MODE_INPUT;
    config.pull_up_en = GPIO_PULLUP_ENABLE;
    config.pull_down_en = GPIO_PULLDOWN_DISABLE;
    config.intr_type = GPIO_INTR_DISABLE;
    return gpio_config(&config) == ESP_OK;
}

}  // namespace CardenzaHAL::Board

#include "keyboard.h"
#include "internal/space_filter.h"

#include "internal/keyboard_driver.h"
#include "internal/flash_guard.h"
#include "internal/overlay.h"
#include "system/settings_appliers.h"

namespace CardenzaHAL::Keyboard {

namespace {

KeyboardDriver keyboard;

// The board's settings (system/settings_appliers.h): the key lights' master level, and the lights held dark
// around a flash write (their scan interrupt is not in IRAM and would leave one row lit).
void ApplyBoardKeyLights(int level)
{
    keyboard.setLEDGlobalBrightness(static_cast<uint8_t>(level));
}

void DarkForFlash(bool writing)
{
    keyboard.holdLightsDark(writing);
}

}  // namespace

bool init()
{
    const bool started = keyboard.init();
    // After the start (the master level's PWM is up then): the board's level, once CardenzaHAL::Init read it.
    Settings::OnChange(Settings::Id::KeyBrightness, ApplyBoardKeyLights);
    (void)Settings::OnFlashWrite(DarkForFlash, Settings::kFlashGuardKeyLights);
    return started;
}

Point2D_t getKey()
{
    return keyboard.getKey();
}

uint8_t getKeyNum(Point2D_t keyCoor)
{
    return keyboard.getKeyNum(keyCoor);
}

void updateKeyList()
{
    keyboard.updateKeyList();
}

std::vector<Point2D_t>& keyList()
{
    return keyboard.keyList();
}

bool isKeyPressing(int keyNum)
{
    return keyboard.isKeyPressing(keyNum);
}

bool isChanged()
{
    return keyboard.isChanged();
}

uint8_t isPressed()
{
    return keyboard.isPressed();
}

bool enableLED(bool enabled)
{
    return keyboard.enableLED(enabled);
}

void setLED(Point2D_t pos, uint8_t brightness)
{
    keyboard.setLED(pos, brightness);
}

void setLEDFrame(const LedFrame& levels)
{
    keyboard.setLEDFrame(levels);
}

void clearAllLEDs()
{
    keyboard.clearAllLEDs();
}

void setAllLEDs(uint8_t brightness)
{
    keyboard.setAllLEDs(brightness);
}

void setLEDGlobalBrightness(uint8_t level)
{
    keyboard.setLEDGlobalBrightness(level);
}

uint8_t ledGlobalBrightness()
{
    return keyboard.ledGlobalBrightness();
}

}  // namespace CardenzaHAL::Keyboard

namespace CardenzaHAL::Keyboard::detail {

void BeginOverlay(const LedFrame& lights)
{
    keyboard.beginOverlay(lights);
}

void EndOverlay()
{
    keyboard.endOverlay();
}

std::size_t OverlayKeys(Point2D_t* keys, std::size_t capacity)
{
    return keyboard.overlayKeys(keys, capacity);
}

bool KeyDown(int number)
{
    Point2D_t keys[16];
    const std::size_t count = keyboard.overlayKeys(keys, 16);
    for (std::size_t i = 0; i < count; ++i)
        if (keyboard.getKeyNum(keys[i]) == number) return true;
    return false;
}

void LightsOffForSleep()
{
    keyboard.lightsOffForSleep();
}

void HoldLightsDark(bool dark)
{
    keyboard.holdLightsDark(dark);
}

void SetOverlayFloor(bool on)
{
    keyboard.setOverlayFloor(on);
}

}  // namespace CardenzaHAL::Keyboard::detail

// hooks/hooks.h's keys down (the scan's, whatever the overlay hides from the firmware), by number.
std::size_t CardenzaHAL::Hooks::KeysDown(uint8_t* numbers, std::size_t capacity)
{
    Keyboard::Point2D_t keys[16];
    const std::size_t count = Keyboard::keyboard.overlayKeys(keys, capacity < 16 ? capacity : 16);
    for (std::size_t i = 0; i < count; ++i) numbers[i] = Keyboard::keyboard.getKeyNum(keys[i]);
    return count;
}

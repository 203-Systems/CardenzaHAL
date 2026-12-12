#pragma once

#include <cstdint>

// What the HAL's own pictures (the system menu, the screenshot's card: black, white and grey, drawn with the
// 203 Launcher's code in ui/launcher/) put on the panel. Pure.
namespace CardenzaHAL::UI {

// A grey as the HAL's panel takes it: RGB565 in the processor's byte order (the HAL sets the panel to
// little-endian data; the Launcher sends its own setup of the panel the bytes swapped, and its swapped
// pixels were other colours here until 2026-11-18), and neutral: red and blue the grey's five bits, green
// those five bits as the panel widens them to six (the top bit again at the bottom). The Launcher's own
// Lcd::rgb takes green's sixth bit from the grey instead, which is a step of green more or less than the
// red and blue beside it on half the greys (20, the selection bar: a little green; 170, the details: a
// little magenta): the HAL's pictures show black, white and grey only.
inline uint16_t PanelGrey(uint8_t grey)
{
    const uint16_t five = grey >> 3;
    return static_cast<uint16_t>(five << 11 | (five << 1 | five >> 4) << 5 | five);
}

// The pixel is a neutral grey (PanelGrey's rule).
inline bool PanelNeutral(uint16_t pixel)
{
    const int red = pixel >> 11, green = (pixel >> 5) & 63, blue = pixel & 31;
    return red == blue && green == (red << 1 | red >> 4);
}

}  // namespace CardenzaHAL::UI

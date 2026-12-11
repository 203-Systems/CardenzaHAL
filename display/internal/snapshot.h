#pragma once

#include <cstdint>

// A look at the firmware's frame. Internal to the display: the HAL's other modules use hooks/hooks.h's calls
// (RequestFrame, FrameTaken, LastFrame, PanelDraws), which forward to these.
namespace CardenzaHAL::Display::detail {

    // The next frame the firmware presents (Present, PresentChanged) is copied into `frame` (WIDTH * HEIGHT,
    // as presented); nullptr withdraws the request. Costs the firmware one copy, once.
    void RequestSnapshot(uint16_t* frame);
    // The requested frame has been copied (true once, then the request is over).
    bool SnapshotTaken();
    // The framebuffer the firmware last presented (null: it presents none, or draws through the panel's
    // handles itself). Its memory is the firmware's: read it as it is now.
    const uint16_t* LastFramebuffer();
    // For a firmware that draws through the panel's handles itself (esp_lcd_panel_draw_bitmap): the screen as
    // it drew it, copied by the HAL as it drew (PSRAM, from its first draw). Null: it drew nothing that way, or
    // there was no PSRAM for the copy.
    const uint16_t* PanelDrawsCopy();

}  // namespace CardenzaHAL::Display::detail

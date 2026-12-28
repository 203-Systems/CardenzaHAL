// ESP-NOW between boards (net/now.h, docs/ESP-NOW.md): flash this on two or more Cardenzas; a key held on one lights
// on all of them.
//
// What is sent is the state (which keys are down), not the change: a lost message is made good by the next one, and one
// that comes twice changes nothing. Each board says it when it changes and ten times a second.
#include "cardenzaHAL.h"

#include <cinttypes>
#include <cstdint>
#include <cstring>

#include <esp_heap_caps.h>
#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "net/now.h"

namespace {

namespace Keyboard = CardenzaHAL::Keyboard;
namespace Now = CardenzaHAL::Now;

constexpr char kTag[] = "esp_now";
constexpr uint32_t kSendEveryMs = 100;
constexpr uint32_t kGoneAfterMs = 500;  // a board not heard for this long holds nothing

struct Board {
    Now::Address address;
    uint64_t keys = 0;
    uint32_t heardMs = 0;
    bool used = false;
};
Board g_boards[8];

Board* BoardFor(const Now::Address& address)
{
    for (Board& board : g_boards)
        if (board.used && board.address == address) return &board;
    for (Board& board : g_boards)
    {
        if (board.used) continue;
        board.used = true;
        board.address = address;
        ESP_LOGI(kTag, "heard a new board, ...%02X:%02X", address.bytes[4], address.bytes[5]);
        return &board;
    }
    return nullptr;
}

unsigned FreeInternal()
{
    return static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
}

}  // namespace

extern "C" void app_main()
{
    if (!CardenzaHAL::Init()) return;
    Keyboard::enableLED(true);

    const unsigned before = FreeInternal();
    const Now::Result started = Now::Start();
    ESP_LOGI(kTag, "Start: %s, internal RAM %u -> %u", started == Now::Result::Ok ? "ok" : "failed", before,
             FreeInternal());

    uint64_t sentKeys = 0;
    uint32_t sentMs = 0;
    uint32_t reportMs = 0;
    while (true)
    {
        const uint32_t now = pdTICKS_TO_MS(xTaskGetTickCount());
        Keyboard::updateKeyList();
        uint64_t mine = 0;
        for (const auto& key : Keyboard::keyList()) mine |= uint64_t{1} << (key.y * Keyboard::LED_COLUMNS + key.x);
        if (mine != sentKeys || now - sentMs >= kSendEveryMs)
        {
            // Busy or Away: the next round says it again.
            if (Now::Broadcast(&mine, sizeof(mine)) == Now::Result::Ok) sentKeys = mine;
            sentMs = now;
        }

        Now::Message message;
        while (Now::Receive(message))
        {
            Board* board = message.length == sizeof(uint64_t) ? BoardFor(message.from) : nullptr;
            if (board == nullptr) continue;
            std::memcpy(&board->keys, message.data, sizeof(board->keys));
            board->heardMs = now;
        }

        uint64_t lit = mine;
        for (const Board& board : g_boards)
            if (board.used && now - board.heardMs < kGoneAfterMs) lit |= board.keys;
        Keyboard::LedFrame leds{};
        for (std::size_t i = 0; i < leds.size() && i < 64; ++i) leds[i] = (lit >> i & 1) != 0 ? 15 : 0;
        Keyboard::setLEDFrame(leds);

        if (now - reportMs >= 5000)
        {
            reportMs = now;
            const Now::Status s = Now::GetStatus();
            ESP_LOGI(kTag, "channel %u, sent %" PRIu32 ", received %" PRIu32 ", dropped %" PRIu32 ", foreign %" PRIu32
                           ", internal RAM %u", s.channel, s.delivered, s.received, s.dropped, s.foreign, FreeInternal());
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

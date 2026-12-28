#pragma once
// The part of ESP-IDF net/now.cpp uses, for tests/now_test.cpp: a radio that remembers what it was told, and a
// FreeRTOS queue that behaves (static storage, timeouts, several tasks). The include names are generated shims
// (tests/CMakeLists.txt).
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>

// esp_timer.h: microseconds since some moment.
inline int64_t esp_timer_get_time()
{
    return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

using esp_err_t = int;
#define ESP_OK 0
#define ESP_FAIL (-1)
#define ESP_ERR_NO_MEM 0x101
#define ESP_ERR_INVALID_STATE 0x103
#define ESP_ERR_ESPNOW_NO_MEM 0x3067
inline const char* esp_err_to_name(esp_err_t) { return "error"; }

#define ESP_LOGI(tag, ...) ((void)(tag))
#define ESP_LOGE(tag, ...) ((void)(tag))

#define MALLOC_CAP_SPIRAM 1
#define MALLOC_CAP_INTERNAL 2
#define MALLOC_CAP_8BIT 4
inline int g_liveBlocks = 0;
inline bool g_noMemory = false;
inline void* heap_caps_malloc_prefer(std::size_t size, std::size_t, ...)
{
    if (g_noMemory) return nullptr;
    ++g_liveBlocks;
    return std::malloc(size);
}
inline void heap_caps_free(void* block)
{
    if (block != nullptr) --g_liveBlocks;
    std::free(block);
}

#define ESP_MAC_WIFI_STA 0
inline esp_err_t esp_read_mac(uint8_t* mac, int)
{
    const uint8_t mine[6] = {0x70, 0xAF, 0x09, 1, 2, 3};
    std::memcpy(mac, mine, 6);
    return ESP_OK;
}

// ---- FreeRTOS
using TickType_t = uint32_t;
using BaseType_t = int;
#define pdTRUE 1
#define pdFALSE 0
#define pdMS_TO_TICKS(ms) static_cast<TickType_t>(ms)
inline TickType_t xTaskGetTickCount()
{
    using namespace std::chrono;
    return static_cast<TickType_t>(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}
inline void vTaskDelay(TickType_t ticks) { std::this_thread::sleep_for(std::chrono::milliseconds(ticks)); }

struct StaticQueue_t {
    std::mutex mutex;
    std::condition_variable came;
    uint8_t* storage = nullptr;
    std::size_t capacity = 0, itemSize = 0, first = 0, count = 0;
};
using QueueHandle_t = StaticQueue_t*;
inline QueueHandle_t xQueueCreateStatic(std::size_t capacity, std::size_t itemSize, uint8_t* storage, StaticQueue_t* q)
{
    q->storage = storage;
    q->capacity = capacity;
    q->itemSize = itemSize;
    q->first = q->count = 0;
    return q;
}
inline void vQueueDelete(QueueHandle_t q) { q->storage = nullptr; }
inline BaseType_t xQueueSend(QueueHandle_t q, const void* item, TickType_t)
{
    std::lock_guard<std::mutex> lock(q->mutex);
    if (q->count == q->capacity) return pdFALSE;
    std::memcpy(q->storage + (q->first + q->count++) % q->capacity * q->itemSize, item, q->itemSize);
    q->came.notify_one();
    return pdTRUE;
}
inline BaseType_t xQueueReceive(QueueHandle_t q, void* item, TickType_t wait)
{
    std::unique_lock<std::mutex> lock(q->mutex);
    if (!q->came.wait_for(lock, std::chrono::milliseconds(wait), [q] { return q->count != 0; })) return pdFALSE;
    std::memcpy(item, q->storage + q->first * q->itemSize, q->itemSize);
    q->first = (q->first + 1) % q->capacity;
    --q->count;
    return pdTRUE;
}

// ---- Wi-Fi and ESP-NOW (behaviour in now_test.cpp)
enum wifi_second_chan_t { WIFI_SECOND_CHAN_NONE };
enum wifi_interface_t { WIFI_IF_STA };
esp_err_t esp_wifi_set_max_tx_power(int8_t quarterDbm);
esp_err_t esp_wifi_get_channel(uint8_t* primary, wifi_second_chan_t* second);

#define ESP_NOW_ETH_ALEN 6
#define ESP_NOW_KEY_LEN 16
#define ESP_NOW_MAX_DATA_LEN 250
#define ESP_NOW_MAX_TOTAL_PEER_NUM 20
#define ESP_NOW_MAX_ENCRYPT_PEER_NUM 6
struct wifi_pkt_rx_ctrl_t {
    signed rssi : 8;
};
struct esp_now_recv_info_t {
    uint8_t* src_addr;
    uint8_t* des_addr;
    wifi_pkt_rx_ctrl_t* rx_ctrl;
};
struct esp_now_peer_info_t {
    uint8_t peer_addr[6];
    uint8_t lmk[16];
    uint8_t channel;
    wifi_interface_t ifidx;
    bool encrypt;
    void* priv;
};
enum esp_now_send_status_t { ESP_NOW_SEND_SUCCESS, ESP_NOW_SEND_FAIL };
using esp_now_recv_cb_t = void (*)(const esp_now_recv_info_t*, const uint8_t*, int);
using esp_now_send_cb_t = void (*)(const uint8_t*, esp_now_send_status_t);
esp_err_t esp_now_init();
esp_err_t esp_now_deinit();
esp_err_t esp_now_register_recv_cb(esp_now_recv_cb_t cb);
esp_err_t esp_now_unregister_recv_cb();
esp_err_t esp_now_register_send_cb(esp_now_send_cb_t cb);
esp_err_t esp_now_unregister_send_cb();
bool esp_now_is_peer_exist(const uint8_t* address);
esp_err_t esp_now_add_peer(const esp_now_peer_info_t* peer);
esp_err_t esp_now_mod_peer(const esp_now_peer_info_t* peer);
esp_err_t esp_now_del_peer(const uint8_t* address);
esp_err_t esp_now_send(const uint8_t* address, const uint8_t* data, std::size_t length);

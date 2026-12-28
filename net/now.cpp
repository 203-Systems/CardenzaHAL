#include "net/now.h"

#include <atomic>
#include <cstring>
#include <mutex>
#include <string>

#include <esp_err.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_now.h>
#include <esp_timer.h>
#include <esp_wifi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>

#include "chip/chip.h"
#include "net/internal/shared_use.h"
#include "storage/app_dir.h"

namespace CardenzaHAL::Now {

namespace {

constexpr char kTag[] = "CardenzaNow";
constexpr uint8_t kMaxQueue = 64;
constexpr TickType_t kReceiveSlice = pdMS_TO_TICKS(50);

static_assert(Logic::kFrameBytes == ESP_NOW_MAX_DATA_LEN);
static_assert(kMaxPeers + 1 <= ESP_NOW_MAX_TOTAL_PEER_NUM);
static_assert(kMaxEncryptedPeers <= ESP_NOW_MAX_ENCRYPT_PEER_NUM);
static_assert(kKeyBytes == ESP_NOW_KEY_LEN);
static_assert(sizeof(Address) == ESP_NOW_ETH_ALEN);

struct Peer {
    Address address;
    bool used = false;
    bool encrypted = false;
    uint8_t key[kKeyBytes] = {};
};

// Locks, always in this order: Net's RadioMutex (Start, Stop, and Net around the sharer's calls), then g_mutex
// (everything ESP-NOW's own API is called under, the peers). Send takes g_mutex alone, so it never waits for Net to
// connect. ESP-NOW's callbacks run on the Wi-Fi task and take neither.
std::mutex g_mutex;
Peer g_peers[kMaxPeers];
bool g_ownRadio = false;    // the radio is up through Net's RadioUp, not Net's connection
uint8_t g_configChannel = 1;
int8_t g_powerDbm = kMaxPowerDbm;

std::atomic<bool> g_running{false};
std::atomic<bool> g_onAir{false};  // ESP-NOW is up
std::atomic<int> g_error{0};

// What the callbacks and Receive use while g_running; Stop clears g_running, then waits for g_users to be 0.
std::atomic<int> g_users{0};
StaticQueue_t g_queueControl;  // internal RAM: a queue's lock does not work in PSRAM
uint8_t* g_queueStorage = nullptr;
QueueHandle_t g_queue = nullptr;
bool g_raw = false;
uint32_t g_group = 0;

std::atomic<uint32_t> g_delivered{0};
std::atomic<uint32_t> g_lost{0};
std::atomic<uint32_t> g_received{0};
std::atomic<uint32_t> g_dropped{0};
std::atomic<uint32_t> g_foreign{0};

class InUse {
public:
    InUse() { g_users.fetch_add(1); }
    ~InUse() { g_users.fetch_sub(1); }
    InUse(const InUse&) = delete;
    InUse& operator=(const InUse&) = delete;
};

void OnReceived(const esp_now_recv_info_t* info, const uint8_t* frame, int length)
{
    const int64_t atUs = esp_timer_get_time();
    InUse use;
    if (!g_running.load() || info == nullptr || length <= 0) return;
    const uint8_t* data = nullptr;
    std::size_t dataLength = 0;
    if (!Logic::Unpack(g_raw, g_group, frame, static_cast<std::size_t>(length), data, dataLength))
    {
        g_foreign.fetch_add(1);
        return;
    }
    // On the Wi-Fi task's stack (its own is 6.6 KB; a message is about 260 bytes).
    Message message;
    std::memcpy(message.from.bytes, info->src_addr, sizeof(message.from.bytes));
    message.broadcast = info->des_addr != nullptr &&
                        std::memcmp(info->des_addr, kBroadcast.bytes, sizeof(kBroadcast.bytes)) == 0;
    message.rssi = info->rx_ctrl != nullptr ? static_cast<int8_t>(info->rx_ctrl->rssi) : 0;
    message.atUs = atUs;
    message.length = static_cast<uint8_t>(dataLength);
    std::memcpy(message.data, data, dataLength);
    if (xQueueSend(g_queue, &message, 0) == pdTRUE)
        g_received.fetch_add(1);
    else
        g_dropped.fetch_add(1);
}

// The first argument is the address in ESP-IDF 5.3 and a struct from 5.5 on; only the outcome is used.
template <typename Info>
void OnSent(const Info*, esp_now_send_status_t status)
{
    (status == ESP_NOW_SEND_SUCCESS ? g_delivered : g_lost).fetch_add(1);
}

Result ResultFor(esp_err_t error)
{
    if (error == ESP_OK) return Result::Ok;
    if (error == ESP_ERR_ESPNOW_NO_MEM) return Result::Busy;
    g_error = error;
    return error == ESP_ERR_NO_MEM ? Result::NoMemory : Result::Failed;
}

// ESP-NOW's own list of peers (g_mutex held, on the air). Channel 0: whichever the radio is on.
esp_err_t TellRadio(const Address& address, const uint8_t* key)
{
    esp_now_peer_info_t info = {};
    std::memcpy(info.peer_addr, address.bytes, sizeof(info.peer_addr));
    info.channel = 0;
    info.ifidx = WIFI_IF_STA;
    info.encrypt = key != nullptr;
    if (key != nullptr) std::memcpy(info.lmk, key, sizeof(info.lmk));
    return esp_now_is_peer_exist(info.peer_addr) ? esp_now_mod_peer(&info) : esp_now_add_peer(&info);
}

Peer* Find(const Address& address)
{
    for (Peer& peer : g_peers)
        if (peer.used && peer.address == address) return &peer;
    return nullptr;
}

// g_mutex held.
Result Add(const Address& address, const uint8_t* key)
{
    Peer* peer = Find(address);
    std::size_t encrypted = 0;
    Peer* free = nullptr;
    for (Peer& other : g_peers)
    {
        if (other.used && other.encrypted && &other != peer) ++encrypted;
        if (!other.used && free == nullptr) free = &other;
    }
    if (key != nullptr && encrypted >= kMaxEncryptedPeers) return Result::PeersFull;
    if (peer == nullptr) peer = free;
    if (peer == nullptr) return Result::PeersFull;
    const Result result = ResultFor(TellRadio(address, key));
    if (result != Result::Ok) return result;
    peer->used = true;
    peer->address = address;
    peer->encrypted = key != nullptr;
    if (key != nullptr)
        std::memcpy(peer->key, key, sizeof(peer->key));
    else
        std::memset(peer->key, 0, sizeof(peer->key));
    return Result::Ok;
}

// Off the air (RadioMutex held).
void StepAside()
{
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_onAir.exchange(false))
    {
        esp_now_unregister_recv_cb();
        esp_now_unregister_send_cb();
        esp_now_deinit();
        // Net's connection goes on at full power.
        if (!g_ownRadio && g_powerDbm != kMaxPowerDbm) esp_wifi_set_max_tx_power(kMaxPowerDbm * 4);
    }
    if (g_ownRadio) Net::Internal::RadioDown();
    g_ownRadio = false;
}

// On the air (RadioMutex held): over Net's connection when there is one, else on the radio alone.
esp_err_t GoOnAir()
{
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_onAir) return ESP_OK;
    esp_err_t error = ESP_OK;
    if (!Net::Internal::NetHasWifi())
    {
        error = Net::Internal::RadioUp(g_configChannel);
        g_ownRadio = error == ESP_OK;
    }
    bool started = false;
    if (error == ESP_OK)
    {
        error = esp_now_init();
        started = error == ESP_OK;
    }
    if (error == ESP_OK) error = esp_now_register_recv_cb(OnReceived);
    if (error == ESP_OK) error = esp_now_register_send_cb(OnSent);
    if (error == ESP_OK) error = TellRadio(kBroadcast, nullptr);
    // In quarters of a dBm.
    if (error == ESP_OK && g_powerDbm != kMaxPowerDbm) error = esp_wifi_set_max_tx_power(g_powerDbm * 4);
    for (const Peer& peer : g_peers)
        if (error == ESP_OK && peer.used) error = TellRadio(peer.address, peer.encrypted ? peer.key : nullptr);
    if (error == ESP_OK)
    {
        g_onAir = true;
        return ESP_OK;
    }
    g_error = error;
    if (started)
    {
        esp_now_unregister_recv_cb();
        esp_now_unregister_send_cb();
        esp_now_deinit();
    }
    if (g_ownRadio) Net::Internal::RadioDown();
    g_ownRadio = false;
    return error;
}

void ComeBack()
{
    const esp_err_t error = GoOnAir();
    if (error != ESP_OK) ESP_LOGE(kTag, "the radio did not come back (%s)", esp_err_to_name(error));
}

constexpr Net::Internal::RadioSharer kSharer = {StepAside, ComeBack};

// RadioMutex held. Nobody new enters once g_running is false; who is inside leaves within kReceiveSlice.
void FreeQueue()
{
    g_running = false;
    while (g_users.load() != 0) vTaskDelay(1);
    if (g_queue != nullptr) vQueueDelete(g_queue);
    g_queue = nullptr;
    heap_caps_free(g_queueStorage);
    g_queueStorage = nullptr;
}

}  // namespace

Result Start(const Config& config)
{
    if (!Logic::ValidChannel(config.channel) || config.queue == 0 || config.queue > kMaxQueue) return Result::Invalid;
    if (config.powerDbm < kMinPowerDbm || config.powerDbm > kMaxPowerDbm) return Result::Invalid;
    std::lock_guard<std::mutex> radio(Net::Internal::RadioMutex());
    if (g_running) return ResultFor(GoOnAir());

    g_queueStorage = static_cast<uint8_t*>(heap_caps_malloc_prefer(sizeof(Message) * config.queue, 2,
                                                                   MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT,
                                                                   MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    if (g_queueStorage == nullptr) return Result::NoMemory;
    g_queue = xQueueCreateStatic(config.queue, sizeof(Message), g_queueStorage, &g_queueControl);
    g_raw = config.raw;
    g_group = config.raw ? 0 : Logic::GroupHash(config.group != nullptr ? config.group : Storage::AppName().c_str());
    g_configChannel = config.channel;
    g_powerDbm = config.powerDbm;
    for (std::atomic<uint32_t>* count : {&g_delivered, &g_lost, &g_received, &g_dropped, &g_foreign}) *count = 0;
    g_error = 0;
    g_running = true;

    const esp_err_t error = GoOnAir();
    if (error != ESP_OK)
    {
        FreeQueue();
        ESP_LOGE(kTag, "Start: %s%s", esp_err_to_name(error),
                 error == ESP_ERR_INVALID_STATE ? " (Wi-Fi runs outside the HAL)" : "");
        return ResultFor(error);
    }
    Net::Internal::SetRadioSharer(&kSharer);
    ESP_LOGI(kTag, "on the air, channel %u%s", static_cast<unsigned>(GetStatus().channel),
             g_ownRadio ? "" : " (the router's)");
    return Result::Ok;
}

void Stop()
{
    std::lock_guard<std::mutex> radio(Net::Internal::RadioMutex());
    if (!g_running) return;
    Net::Internal::SetRadioSharer(nullptr);
    StepAside();
    FreeQueue();
    std::lock_guard<std::mutex> lock(g_mutex);
    for (Peer& peer : g_peers) peer = Peer{};
    ESP_LOGI(kTag, "stopped");
}

bool Running()
{
    return g_running;
}

Address Self()
{
    Address address;
    Chip::Address(Chip::Network::WifiStation, address.bytes);
    return address;
}

Result Send(const Address& to, const void* data, std::size_t length)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_running) return Result::NotRunning;
    uint8_t frame[Logic::kFrameBytes];
    const std::size_t frameLength = Logic::Pack(g_raw, g_group, data, length, frame);
    if (frameLength == 0) return Result::Invalid;
    if (!g_onAir) return Result::Away;
    if (to != kBroadcast && Find(to) == nullptr)
    {
        const Result added = Add(to, nullptr);
        if (added != Result::Ok) return added;
    }
    return ResultFor(esp_now_send(to.bytes, frame, frameLength));
}

Result Broadcast(const void* data, std::size_t length)
{
    return Send(kBroadcast, data, length);
}

Result AddPeer(const Address& address, const uint8_t* key)
{
    if (address == kBroadcast) return key == nullptr ? Result::Ok : Result::Invalid;
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_running) return Result::NotRunning;
    if (!g_onAir) return Result::Away;
    return Add(address, key);
}

void RemovePeer(const Address& address)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    Peer* peer = Find(address);
    if (peer == nullptr) return;
    if (g_onAir) esp_now_del_peer(address.bytes);
    *peer = Peer{};
}

bool Receive(Message& message, uint32_t waitMs)
{
    const TickType_t start = xTaskGetTickCount();
    const TickType_t wait = pdMS_TO_TICKS(waitMs);
    InUse use;
    while (g_running)
    {
        const TickType_t waited = xTaskGetTickCount() - start;
        const TickType_t left = waited < wait ? wait - waited : 0;
        if (xQueueReceive(g_queue, &message, left < kReceiveSlice ? left : kReceiveSlice) == pdTRUE) return true;
        if (left <= kReceiveSlice) return false;
    }
    return false;
}

Status GetStatus()
{
    Status status;
    std::lock_guard<std::mutex> lock(g_mutex);
    status.running = g_running;
    status.radio = g_onAir;
    status.sharesWifi = g_onAir && !g_ownRadio;
    if (g_onAir)
    {
        wifi_second_chan_t second = WIFI_SECOND_CHAN_NONE;
        esp_wifi_get_channel(&status.channel, &second);
    }
    for (const Peer& peer : g_peers) status.peers += peer.used ? 1 : 0;
    status.delivered = g_delivered;
    status.lost = g_lost;
    status.received = g_received;
    status.dropped = g_dropped;
    status.foreign = g_foreign;
    status.error = g_error;
    return status;
}

}  // namespace CardenzaHAL::Now

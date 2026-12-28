#include "net/link.h"

#include <atomic>
#include <mutex>
#include <new>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "net/now.h"
#include "system/psram_task.h"

namespace CardenzaHAL::Link {

namespace {

std::mutex g_life;   // Start and Stop, one at a time; taken before g_mutex
std::mutex g_mutex;  // g_core
Core* g_core = nullptr;

// Link's own task: what is heard and said may not wait for a firmware's loop that loads a project or writes to the
// card. After three seconds of that this device was gone for the others. Above a user interface and a card's reader,
// below the radio's own task; it works for some 0.1 ms at a time. Its stack may be PSRAM: it never writes to the flash.
constexpr uint32_t kTaskStackBytes = 4096;
constexpr UBaseType_t kTaskPriority = 8;
constexpr BaseType_t kTaskCore = 0;  // the radio's
constexpr uint32_t kTaskEveryMs = 5;
std::atomic<TaskHandle_t> g_task{nullptr};
std::atomic<bool> g_ending{false};
std::atomic<bool> g_ended{false};

void Service(void*)
{
    const TickType_t wait = pdMS_TO_TICKS(kTaskEveryMs) > 0 ? pdMS_TO_TICKS(kTaskEveryMs) : 1;
    while (!g_ending)
    {
        Tick();
        ulTaskNotifyTake(pdTRUE, wait);
    }
    g_ended = true;
    vTaskSuspend(nullptr);  // Stop deletes it
}

void StartTask()
{
    g_ending = false;
    g_ended = false;
    TaskHandle_t task = nullptr;
    const BaseType_t made =
        System::StartTaskInPsram(Service, "link", kTaskStackBytes, nullptr, kTaskPriority, &task, kTaskCore);
    if (made != pdPASS) ESP_LOGW("CardenzaLink", "no memory for its task: the firmware's Tick carries it alone");
    g_task = made == pdPASS ? task : nullptr;
}

void EndTask()
{
    const TaskHandle_t task = g_task.exchange(nullptr);
    if (task == nullptr) return;
    g_ending = true;
    xTaskNotifyGive(task);
    while (!g_ended) vTaskDelay(1);
    vTaskDeleteWithCaps(task);
}

// Something to say: now, not at the task's next turn.
void Wake()
{
    if (const TaskHandle_t task = g_task) xTaskNotifyGive(task);
}
// Eight devices for some 300 ms in which the firmware's loop does not come round.
constexpr uint8_t kQueue = 32;

uint32_t OwnId()
{
    // The last four bytes of the address are different on every chip; the first two are the maker's.
    const Now::Address self = Now::Self();
    const uint32_t id = static_cast<uint32_t>(self.bytes[2]) << 24 | static_cast<uint32_t>(self.bytes[3]) << 16 |
                        static_cast<uint32_t>(self.bytes[4]) << 8 | self.bytes[5];
    return id != 0 ? id : 1;
}

}  // namespace

bool Start(const char* name)
{
    std::lock_guard<std::mutex> life(g_life);
    std::unique_lock<std::mutex> lock(g_mutex);
    if (g_core != nullptr) return true;
    Now::Config config;
    config.group = "203Link";
    config.powerDbm = kPowerDbm;
    config.queue = kQueue;
    if (Now::Start(config) != Now::Result::Ok) return false;
    // 2 KB, read some 200 times a second by one task: PSRAM where there is some.
    void* const room = heap_caps_malloc_prefer(sizeof(Core), 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (room == nullptr) Now::Stop();
    if (room == nullptr) return false;
    g_core = new (room) Core(OwnId(), name, kNearDbm);
    lock.unlock();
    StartTask();
    return true;
}

void Stop()
{
    std::lock_guard<std::mutex> life(g_life);
    EndTask();
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_core == nullptr) return;
    Now::Stop();
    g_core->~Core();
    heap_caps_free(g_core);
    g_core = nullptr;
}

bool Running()
{
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_core != nullptr;
}

void Tick()
{
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_core == nullptr) return;
    Now::Message message;
    for (int i = 0; i < kQueue && Now::Receive(message); ++i)
        g_core->Hear(message.data, message.length, message.rssi, message.atUs, esp_random());
    uint8_t beacon[Core::kBeaconBytes];
    static_assert(Core::kBeaconBytes <= Now::kMaxData);
    for (int i = 0; i < kBeaconsAtOnce && g_core->BeaconDue(esp_timer_get_time()); ++i)
    {
        // Sent at once: the time in it is this call's.
        const std::size_t length = g_core->MakeBeacon(esp_timer_get_time(), beacon);
        Now::Broadcast(beacon, length);
    }
}

Status GetStatus()
{
    Status status;
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_core == nullptr) return status;
    status.running = true;
    status.radio = Now::GetStatus().radio;
    status.inStep = g_core->InStep();
    status.id = g_core->Id();
    status.group = g_core->Group();
    status.members = g_core->Members();
    status.joins = g_core->Joins();
    status.timeline = g_core->Now();
    status.offsetUs = g_core->OffsetUs();
    status.changeMs = g_core->ChangeMs();
    status.offer = g_core->Offer(esp_timer_get_time());
    status.waiting = g_core->Waiting();
    status.peerCount = g_core->Peers(status.peers, kMaxPeers);
    return status;
}

void Agree(uint32_t peerId)
{
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_core != nullptr) g_core->Agree(peerId, esp_timer_get_time());
    }
    Wake();
}

void Refuse(uint32_t peerId)
{
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_core != nullptr) g_core->Refuse(peerId, esp_timer_get_time());
    }
    Wake();
}

void Leave()
{
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_core != nullptr) g_core->Leave();
    }
    Wake();
}

void SetTempo(uint32_t milliBpm)
{
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_core != nullptr) g_core->SetTempo(milliBpm, esp_timer_get_time());
    }
    Wake();
}

void Play()
{
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_core != nullptr) g_core->Play(esp_timer_get_time());
    }
    Wake();
}

void StopPlaying()
{
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_core != nullptr) g_core->Stop();
    }
    Wake();
}

double BeatAt(int64_t atUs)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_core != nullptr ? g_core->BeatAt(atUs) : 0;
}

int64_t TimeOf(double beat)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_core != nullptr ? g_core->TimeOf(beat) : 0;
}

}  // namespace CardenzaHAL::Link

#include "net/link.h"

#include <mutex>
#include <new>

#include "esp_random.h"
#include "esp_timer.h"
#include "net/now.h"

namespace CardenzaHAL::Link {

namespace {

std::mutex g_mutex;  // g_core
Core* g_core = nullptr;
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
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_core != nullptr) return true;
    Now::Config config;
    config.group = "203Link";
    config.powerDbm = kPowerDbm;
    config.queue = kQueue;
    if (Now::Start(config) != Now::Result::Ok) return false;
    g_core = new (std::nothrow) Core(OwnId(), name, kNearDbm);
    if (g_core == nullptr) Now::Stop();
    return g_core != nullptr;
}

void Stop()
{
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_core == nullptr) return;
    Now::Stop();
    delete g_core;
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
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_core != nullptr) g_core->Agree(peerId, esp_timer_get_time());
}

void Refuse(uint32_t peerId)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_core != nullptr) g_core->Refuse(peerId, esp_timer_get_time());
}

void Leave()
{
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_core != nullptr) g_core->Leave();
}

void SetTempo(uint32_t milliBpm)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_core != nullptr) g_core->SetTempo(milliBpm, esp_timer_get_time());
}

void Play()
{
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_core != nullptr) g_core->Play(esp_timer_get_time());
}

void StopPlaying()
{
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_core != nullptr) g_core->Stop();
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

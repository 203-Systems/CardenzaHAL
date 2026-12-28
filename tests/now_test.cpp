// ESP-NOW (net/now.h): its frames (net/now_logic.h), and net/now.cpp itself over a pretend radio
// (now_fakes/now_stub.h): peers, the queue, stepping aside for Net and coming back, failures that leave nothing behind.
#undef NDEBUG
#include <cassert>
#include <map>
#include <string>
#include <vector>

#include "net/internal/shared_use.h"
#include "net/now.h"
#include "now_stub.h"
#include "storage/app_dir.h"
#include "chip/chip.h"

// The board's address, without the chip (chip/chip.cpp has its own test).
bool CardenzaHAL::Chip::Address(Network, uint8_t mac[6])
{
    const uint8_t mine[6] = {0x70, 0xAF, 0x09, 1, 2, 3};
    std::memcpy(mac, mine, 6);
    return true;
}

namespace Now = CardenzaHAL::Now;
namespace Internal = CardenzaHAL::Net::Internal;
using Now::Address;
using Now::Result;

namespace {

struct Radio {
    bool netWifi = false;  // Net's connection
    bool own = false;      // RadioUp
    bool now = false;      // esp_now_init
    uint8_t channel = 0;
    int ups = 0;
    int quarterDbm = 80;
    esp_err_t upError = ESP_OK, initError = ESP_OK, sendError = ESP_OK, peerError = ESP_OK;
    esp_now_recv_cb_t received = nullptr;
    esp_now_send_cb_t sent = nullptr;
    std::map<std::string, esp_now_peer_info_t> peers;
    std::vector<std::vector<uint8_t>> frames;
    const Internal::RadioSharer* sharer = nullptr;
} g_radio;

std::string Key(const uint8_t* address) { return std::string(reinterpret_cast<const char*>(address), 6); }

Address Other(uint8_t last) { return Address{{2, 0, 0, 0, 0, last}}; }

// What Net does around starting and stopping Wi-Fi (net.cpp, SharerAside).
void NetWifi(bool up)
{
    std::lock_guard<std::mutex> lock(Internal::RadioMutex());
    if (g_radio.sharer) g_radio.sharer->stepAside();
    assert(!g_radio.now && !g_radio.own);
    g_radio.netWifi = up;
    g_radio.channel = up ? 11 : 0;
    if (g_radio.sharer) g_radio.sharer->comeBack();
}

void Hear(const std::vector<uint8_t>& frame, uint8_t from = 9, bool broadcast = true)
{
    Address source = Other(from), target = broadcast ? Now::kBroadcast : Now::Self();
    wifi_pkt_rx_ctrl_t control{-40};
    const esp_now_recv_info_t info{source.bytes, target.bytes, &control};
    g_radio.received(&info, frame.data(), static_cast<int>(frame.size()));
}

std::vector<uint8_t> Frame(const char* group, const std::string& text)
{
    uint8_t frame[Now::Logic::kFrameBytes];
    const std::size_t length = Now::Logic::Pack(false, Now::Logic::GroupHash(group), text.data(), text.size(), frame);
    return {frame, frame + length};
}

void ExpectNothingLeft()
{
    assert(!Now::Running() && !g_radio.now && !g_radio.own && g_radio.peers.empty() && g_radio.received == nullptr);
    assert(g_radio.sharer == nullptr && g_liveBlocks == 0);
}

void TestFrames()
{
    namespace Logic = Now::Logic;
    static_assert(Now::kMaxData == 242 && Now::kMaxRawData == 250);
    assert(Logic::GroupHash("a") == 0xE40C292Cu && Logic::GroupHash("") == 2166136261u);  // FNV-1a's own vectors
    uint8_t frame[Logic::kFrameBytes];
    uint8_t big[251] = {};
    const uint8_t* data = nullptr;
    std::size_t length = 0;
    assert(Logic::Pack(false, 0x11223344, "hi", 2, frame) == 10);
    const uint8_t expected[] = {'C', 'N', 1, 0, 0x44, 0x33, 0x22, 0x11, 'h', 'i'};
    assert(std::memcmp(frame, expected, sizeof(expected)) == 0);
    assert(Logic::Unpack(false, 0x11223344, frame, 10, data, length) && length == 2 && data[0] == 'h');
    assert(!Logic::Unpack(false, 0x11223345, frame, 10, data, length));
    for (std::size_t cut = 0; cut <= 8; ++cut) assert(!Logic::Unpack(false, 0x11223344, frame, cut, data, length));
    frame[2] = 2;
    assert(!Logic::Unpack(false, 0x11223344, frame, 10, data, length));
    assert(Logic::Pack(false, 1, big, 242, frame) == 250 && Logic::Pack(false, 1, big, 243, frame) == 0);
    assert(Logic::Pack(true, 1, big, 250, frame) == 250 && Logic::Pack(true, 1, big, 251, frame) == 0);
    assert(Logic::Pack(true, 1, big, 0, frame) == 0 && Logic::Pack(true, 1, nullptr, 1, frame) == 0);
    assert(Logic::Unpack(true, 1, frame, 250, data, length) && length == 250 && data == frame);
    assert(!Logic::Unpack(true, 1, big, 251, data, length));
    assert(!Logic::ValidChannel(0) && Logic::ValidChannel(1) && Logic::ValidChannel(13) && !Logic::ValidChannel(14));
}

void TestAlone()
{
    assert(Now::Broadcast("x", 1) == Result::NotRunning && Now::AddPeer(Other(1)) == Result::NotRunning);
    Now::Message message;
    assert(!Now::Receive(message, 1000));  // not running: at once
    Now::Config config;
    config.channel = 14;
    assert(Now::Start(config) == Result::Invalid);
    config.channel = 6;
    config.queue = 2;
    assert(Now::Start(config) == Result::Ok && Now::Start(config) == Result::Ok);
    Now::Status status = Now::GetStatus();
    assert(status.running && status.radio && !status.sharesWifi && status.channel == 6 && status.peers == 0);

    assert(Now::Broadcast("hey", 3) == Result::Ok);
    assert(g_radio.frames.back() == Frame("TestApp", "hey"));
    assert(Now::Broadcast("", 0) == Result::Invalid);
    assert(Now::Send(Other(1), "one", 3) == Result::Ok && Now::GetStatus().peers == 1);
    g_radio.sent(nullptr, ESP_NOW_SEND_SUCCESS);
    g_radio.sent(nullptr, ESP_NOW_SEND_FAIL);
    g_radio.sendError = ESP_ERR_ESPNOW_NO_MEM;
    assert(Now::Broadcast("x", 1) == Result::Busy && Now::GetStatus().error == 0);
    g_radio.sendError = ESP_FAIL;
    assert(Now::Broadcast("x", 1) == Result::Failed && Now::GetStatus().error == ESP_FAIL);
    g_radio.sendError = ESP_OK;

    Hear(Frame("TestApp", "a"), 7);
    Hear(Frame("OtherApp", "b"));
    Hear({1, 2, 3});
    Hear(Frame("TestApp", "c"), 8, false);
    Hear(Frame("TestApp", "d"));  // the queue holds 2
    assert(Now::Receive(message) && message.from == Other(7) && message.broadcast && message.length == 1 &&
           message.data[0] == 'a' && message.rssi == -40);
    assert(Now::Receive(message, 10) && message.data[0] == 'c' && !message.broadcast);
    assert(!Now::Receive(message) && !Now::Receive(message, 5));
    status = Now::GetStatus();
    assert(status.received == 2 && status.dropped == 1 && status.foreign == 2 && status.delivered == 1 && status.lost == 1);
    Now::Stop();
    Now::Stop();
    ExpectNothingLeft();
}

void TestPeers()
{
    const uint8_t key[16] = {1, 2, 3};
    assert(Now::Start() == Result::Ok);
    assert(Now::AddPeer(Now::kBroadcast) == Result::Ok && Now::AddPeer(Now::kBroadcast, key) == Result::Invalid);
    for (uint8_t i = 0; i < Now::kMaxEncryptedPeers; ++i) assert(Now::AddPeer(Other(i), key) == Result::Ok);
    assert(Now::AddPeer(Other(100), key) == Result::PeersFull);
    assert(Now::AddPeer(Other(0), key) == Result::Ok);  // again: replaced, not another
    for (uint8_t i = Now::kMaxEncryptedPeers; i < Now::kMaxPeers; ++i) assert(Now::Send(Other(i), "x", 1) == Result::Ok);
    assert(Now::Send(Other(101), "x", 1) == Result::PeersFull);
    assert(g_radio.peers.size() == ESP_NOW_MAX_TOTAL_PEER_NUM);
    Now::RemovePeer(Other(0));
    Now::RemovePeer(Other(200));
    assert(Now::AddPeer(Other(100), key) == Result::Ok && Now::GetStatus().peers == Now::kMaxPeers);
    assert(Now::AddPeer(Other(100)) == Result::Ok && !g_radio.peers[Key(Other(100).bytes)].encrypt);
    Now::RemovePeer(Other(100));
    g_radio.peerError = ESP_FAIL;
    assert(Now::AddPeer(Other(100)) == Result::Failed && Now::GetStatus().peers == Now::kMaxPeers - 1);
    g_radio.peerError = ESP_OK;
    Now::Stop();
    ExpectNothingLeft();
}

void TestSharing()
{
    const uint8_t key[16] = {9};
    Now::Config config;
    config.channel = 3;
    assert(Now::Start(config) == Result::Ok);
    assert(Now::AddPeer(Other(1), key) == Result::Ok && Now::AddPeer(Other(2)) == Result::Ok);
    Hear(Frame("TestApp", "kept"));
    NetWifi(true);  // Net joins: over its connection, on the router's channel, the peers and the queue kept
    Now::Status status = Now::GetStatus();
    assert(status.radio && status.sharesWifi && status.channel == 11 && status.peers == 2 && !g_radio.own);
    assert(g_radio.peers.size() == 3 && g_radio.peers[Key(Other(1).bytes)].encrypt &&
           g_radio.peers[Key(Other(1).bytes)].lmk[0] == 9 && !g_radio.peers[Key(Other(2).bytes)].encrypt);
    Now::Message message;
    assert(Now::Receive(message) && message.length == 4);
    NetWifi(false);  // Net leaves: alone again, on its own channel
    status = Now::GetStatus();
    assert(status.radio && !status.sharesWifi && status.channel == 3 && g_radio.own && g_radio.peers.size() == 3);

    // Between the two it is away: nothing blocks, nothing is lost of the peers.
    {
        std::lock_guard<std::mutex> lock(Internal::RadioMutex());
        g_radio.sharer->stepAside();
        assert(Now::Broadcast("x", 1) == Result::Away && Now::AddPeer(Other(3)) == Result::Away);
        Now::RemovePeer(Other(2));
        assert(Now::GetStatus().running && !Now::GetStatus().radio && Now::GetStatus().channel == 0);
        g_radio.upError = ESP_ERR_NO_MEM;  // and the radio does not come back
        g_radio.sharer->comeBack();
        assert(Now::Broadcast("x", 1) == Result::Away && Now::GetStatus().error == ESP_ERR_NO_MEM);
    }
    assert(Now::Start(config) == Result::NoMemory && Now::Running());
    g_radio.upError = ESP_OK;
    assert(Now::Start(config) == Result::Ok && Now::Broadcast("x", 1) == Result::Ok && g_radio.peers.size() == 2);

    NetWifi(true);
    Now::Stop();  // Net keeps its Wi-Fi
    assert(g_radio.netWifi);
    ExpectNothingLeft();
    assert(Now::Start(config) == Result::Ok && Now::GetStatus().sharesWifi);
    Now::Stop();
    g_radio.netWifi = false;
    ExpectNothingLeft();
}

// How loud: its own radio takes it, and Net's connection gets full power back.
void TestPower()
{
    Now::Config config;
    config.powerDbm = 1;
    assert(Now::Start(config) == Result::Invalid);
    config.powerDbm = 21;
    assert(Now::Start(config) == Result::Invalid);
    g_radio.quarterDbm = 80;
    config.powerDbm = 7;
    assert(Now::Start(config) == Result::Ok && g_radio.quarterDbm == 28);
    Now::Stop();
    g_radio.netWifi = true;
    assert(Now::Start(config) == Result::Ok && g_radio.quarterDbm == 28);
    Now::Stop();
    assert(g_radio.quarterDbm == 80);
    g_radio.netWifi = false;
    ExpectNothingLeft();
}

void TestFailures()
{
    g_noMemory = true;
    assert(Now::Start() == Result::NoMemory);
    g_noMemory = false;
    ExpectNothingLeft();
    g_radio.upError = ESP_ERR_INVALID_STATE;  // Wi-Fi runs outside the HAL
    assert(Now::Start() == Result::Failed);
    g_radio.upError = ESP_OK;
    ExpectNothingLeft();
    g_radio.initError = ESP_FAIL;
    assert(Now::Start() == Result::Failed);
    g_radio.initError = ESP_OK;
    ExpectNothingLeft();
    g_radio.peerError = ESP_FAIL;
    assert(Now::Start() == Result::Failed);
    g_radio.peerError = ESP_OK;
    ExpectNothingLeft();
}

void TestStopWhileReceiving()
{
    for (int round = 0; round < 20; ++round)
    {
        assert(Now::Start() == Result::Ok);
        std::thread receiver([] {
            Now::Message message;
            while (Now::Receive(message, 10000)) {}
        });
        std::thread sender([] {
            for (int i = 0; i < 200; ++i) Now::Broadcast("x", 1);
        });
        for (int i = 0; i < 20; ++i) Hear(Frame("TestApp", "tick"));
        Now::Stop();
        receiver.join();
        sender.join();
        g_radio.frames.clear();
        ExpectNothingLeft();
    }
}

}  // namespace

// ---- The pretend radio
esp_err_t esp_wifi_set_max_tx_power(int8_t quarterDbm)
{
    assert(g_radio.now || g_radio.netWifi);
    g_radio.quarterDbm = quarterDbm;
    return ESP_OK;
}
esp_err_t esp_wifi_get_channel(uint8_t* primary, wifi_second_chan_t*) { *primary = g_radio.channel; return ESP_OK; }
esp_err_t esp_now_init()
{
    assert(!g_radio.now && (g_radio.own || g_radio.netWifi));
    if (g_radio.initError == ESP_OK) g_radio.now = true;
    return g_radio.initError;
}
esp_err_t esp_now_deinit() { assert(g_radio.now); g_radio.now = false; g_radio.peers.clear(); return ESP_OK; }
esp_err_t esp_now_register_recv_cb(esp_now_recv_cb_t cb) { assert(g_radio.now); g_radio.received = cb; return ESP_OK; }
esp_err_t esp_now_unregister_recv_cb() { g_radio.received = nullptr; return ESP_OK; }
esp_err_t esp_now_register_send_cb(esp_now_send_cb_t cb) { assert(g_radio.now); g_radio.sent = cb; return ESP_OK; }
esp_err_t esp_now_unregister_send_cb() { g_radio.sent = nullptr; return ESP_OK; }
bool esp_now_is_peer_exist(const uint8_t* address) { return g_radio.peers.count(Key(address)) != 0; }
esp_err_t esp_now_add_peer(const esp_now_peer_info_t* peer)
{
    assert(g_radio.now && peer->channel == 0);
    if (g_radio.peerError == ESP_OK) g_radio.peers[Key(peer->peer_addr)] = *peer;
    return g_radio.peerError;
}
esp_err_t esp_now_mod_peer(const esp_now_peer_info_t* peer) { return esp_now_add_peer(peer); }
esp_err_t esp_now_del_peer(const uint8_t* address) { g_radio.peers.erase(Key(address)); return ESP_OK; }
esp_err_t esp_now_send(const uint8_t* address, const uint8_t* data, std::size_t length)
{
    assert(g_radio.now && esp_now_is_peer_exist(address));
    if (g_radio.sendError == ESP_OK) g_radio.frames.emplace_back(data, data + length);
    return g_radio.sendError;
}

namespace CardenzaHAL::Net::Internal {
std::mutex& RadioMutex() { static std::mutex mutex; return mutex; }
void SetRadioSharer(const RadioSharer* sharer) { g_radio.sharer = sharer; }
bool NetHasWifi() { return g_radio.netWifi; }
esp_err_t RadioUp(uint8_t channel)
{
    assert(!g_radio.own && !g_radio.netWifi);
    if (g_radio.upError != ESP_OK) return g_radio.upError;
    g_radio.own = true;
    g_radio.channel = channel;
    ++g_radio.ups;
    return ESP_OK;
}
void RadioDown() { assert(!g_radio.now); g_radio.own = false; g_radio.channel = 0; }
}  // namespace CardenzaHAL::Net::Internal

std::string CardenzaHAL::Storage::AppName() { return "TestApp"; }

int main()
{
    TestFrames();
    TestAlone();
    TestPeers();
    TestSharing();
    TestPower();
    TestFailures();
    TestStopWhileReceiving();
    std::puts("now: ok");
    return 0;
}

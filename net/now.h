#pragma once

#include <cstddef>
#include <cstdint>

#include "net/now_logic.h"

// ESP-NOW: small messages straight from one board to others over the 2.4 GHz radio, with no router, no pairing
// and no connection. For Cardenzas (and other Espressif chips) near each other: a tempo, notes, a pattern, a game's
// moves. Phones and computers cannot take part. Guide: docs/ESP-NOW.md.
//
// Nothing runs until Start, and a firmware that never calls Now links nothing of it. It uses the Wi-Fi radio, so it
// shares it with Net (net/net.h) and the presence service, and gives way to them:
//   - alone, it starts the radio without lwIP and without a network, on Config::channel;
//   - while Net is connected, it goes on over the same radio, on the router's channel (the radio has one channel).
//     Boards hear each other only on one channel: all on the same router, or none of them connected;
//   - while Net joins a network or leaves one, Now is away for as long as that takes (Send says Away). Peers, keys
//     and the queue stay.
// A firmware that runs Wi-Fi itself (esp_wifi_init) uses ESP-IDF's esp_now.h itself; Start then answers Failed.
//
// Delivery: a frame to one address is acknowledged by the other radio and repeated by this one, and still can be
// lost; a broadcast is sent once and not acknowledged. A frame may come twice. Send what still makes sense when one
// is missing (a position, not a step), or number the messages.
//
// Any task may call these, never an interrupt. None of them belongs on the audio task: Start and Stop take tens of
// milliseconds or, while Net is joining a network, wait for it (up to its timeout).
namespace CardenzaHAL::Now {

    struct Address {
        uint8_t bytes[6] = {};
        bool operator==(const Address& other) const { return std::memcmp(bytes, other.bytes, sizeof(bytes)) == 0; }
        bool operator!=(const Address& other) const { return !(*this == other); }
    };
    inline constexpr Address kBroadcast{{0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}};

    inline constexpr std::size_t kMaxData = Logic::MaxData(false);    // 242 bytes a message
    inline constexpr std::size_t kMaxRawData = Logic::MaxData(true);  // 250 with Config::raw
    inline constexpr std::size_t kKeyBytes = 16;
    inline constexpr std::size_t kMaxPeers = 19;           // addresses to send to, besides the broadcast's
    inline constexpr std::size_t kMaxEncryptedPeers = 6;   // of them with a key

    enum class Result : uint8_t {
        Ok,
        NotRunning,  // before Start, or after Stop
        Away,        // Net is joining or leaving a network, or the radio did not come back (GetStatus().error)
        Invalid,     // an argument: no data, too much, a channel outside 1-13, a key for the broadcast
        Busy,        // the radio's send buffers are full: try again a few milliseconds later
        PeersFull,   // kMaxPeers, or kMaxEncryptedPeers, are taken: RemovePeer one
        NoMemory,
        Failed,      // ESP-IDF refused (GetStatus().error), or Wi-Fi runs outside the HAL
    };

    inline constexpr int8_t kMinPowerDbm = 2;
    inline constexpr int8_t kMaxPowerDbm = 20;
    inline constexpr int8_t kDefaultPowerDbm = 17;

    struct Config {
        // 1-13, used while Net is not connected. The same on every board.
        uint8_t channel = 1;
        // Only boards with the same group hear each other. nullptr: the firmware's name (AppName(),
        // storage/app_dir.h), so two different firmwares never read each other's messages.
        const char* group = nullptr;
        // No header: bytes exactly as other ESP-NOW devices send them, everything on the channel received.
        bool raw = false;
        // Messages kept until Receive takes them (about 260 bytes each, PSRAM when there is some); 1-64. When it is
        // full, new ones are dropped (GetStatus().dropped).
        uint8_t queue = 16;
        // How loud it sends, 2-20 dBm. Not the most: at 20 one of two Cardenzas measured sent frames that nobody
        // could read, near or far; at 19 and below both were heard alike (docs/ESP-NOW.md).
        int8_t powerDbm = kDefaultPowerDbm;
    };
    // Ok when it already runs too (the configuration then stays: Stop first to change it); it then tries again to
    // bring back a radio that did not come back.
    Result Start(const Config& config = {});
    // Everything given back: the radio (unless Net holds it), the queue, the peers. A Receive that waits returns.
    void Stop();
    bool Running();

    // This board's address, the one others see its messages come from. Works without Start.
    Address Self();

    // Hands one message to the radio and returns; whether it arrived is counted in GetStatus (delivered, lost). An
    // address not sent to before becomes a peer by itself, without encryption.
    Result Send(const Address& to, const void* data, std::size_t length);
    Result Broadcast(const void* data, std::size_t length);

    // A peer with a key: messages to it and from it are encrypted (CCMP). Both boards add each other with the same
    // key. Without a key: a plain peer. Adding one again replaces its key. Broadcasts are never encrypted.
    Result AddPeer(const Address& address, const uint8_t* key = nullptr);
    void RemovePeer(const Address& address);

    struct Message {
        Address from;
        bool broadcast = false;  // sent to everyone, not to this board alone
        int8_t rssi = 0;         // dBm
        int64_t atUs = 0;        // when it came, on this board's clock (esp_timer_get_time)
        uint8_t length = 0;
        uint8_t data[kMaxRawData] = {};
    };
    // The oldest message waiting; false when none came within `waitMs` (0: do not wait) or Now stopped.
    bool Receive(Message& message, uint32_t waitMs = 0);

    struct Status {
        bool running = false;
        bool radio = false;         // on the air now (false: Away)
        bool sharesWifi = false;    // on Net's connection: `channel` is the router's
        uint8_t channel = 0;        // the radio's channel now (0: no radio)
        uint8_t peers = 0;
        uint32_t delivered = 0;     // sent and, to one address, acknowledged
        uint32_t lost = 0;          // to one address, never acknowledged
        uint32_t received = 0;
        uint32_t dropped = 0;       // came while the queue was full
        uint32_t foreign = 0;       // another group's, or not Now's at all
        int error = 0;              // the last esp_err_t that stopped something (0: none)
    };
    Status GetStatus();

}  // namespace CardenzaHAL::Now

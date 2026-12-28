#pragma once

#include <cstddef>
#include <cstdint>

#include "net/link_core.h"

// 203 Link: Cardenzas (and other devices of 203 Systems) near each other share one tempo, one beat and PLAY / STOP,
// over ESP-NOW (net/now.h), with no router and no leader. Two are linked when the users of both say yes: laid on each
// other both are asked, and either may ask a device in range. How it works
// and what goes over the air: docs/LINK.md; the rules themselves, without a board: net/link_core.h.
//
// Link takes Now for itself (its group, its channel), so a firmware uses one or the other. Nothing runs until Start.
// From then on a task of its own (priority 8 on core 0, 4 KB of stack, in PSRAM when there is some) hears and speaks, so
// a firmware whose loop stops for a while (a project being loaded) stays with the others all the same.
// Any task may call these but the audio task and interrupts: a lock is held for some microseconds.
namespace CardenzaHAL::Link {

    // At 5 m in a room with other radios 7 dBm lost 16% of the frames (46% in the worst 10 s), 17 dBm 7% (25%). Not
    // 20: Now::Config::powerDbm.
    inline constexpr int8_t kPowerDbm = 17;
    // As loud as two Cardenzas hear each other at that power only when one lies on the other. Measured on two boards
    // (2026-12-28): stacked -6 at 13 dBm and +2 at 20, so about -1 at 17; side by side, the chips 16 cm apart, -15 to -17.
    // Other angles, hands and cases were not measured, which is one more reason to ask.
    inline constexpr int8_t kNearDbm = -8;

    struct Status {
        bool running = false;
        bool radio = false;    // on the air now
        bool inStep = false;   // in a group, on its time
        uint32_t id = 0;       // this device's
        uint32_t group = 0;    // 0: in none
        std::size_t members = 0;
        uint32_t joins = 0;    // goes up when this device joins a group or makes one
        Timeline timeline;
        int64_t offsetUs = 0;  // the group's time less this device's clock
        int32_t changeMs = -1; // how long this device's last change took until all the others had it; -1: they have not
        uint32_t offer = 0;    // ask the user whether to link with this peer (Agree, Refuse); 0: nothing to ask
        uint32_t waiting = 0;  // this device said yes to this peer, whose user has not yet
        std::size_t peerCount = 0;
        Peer peers[kMaxPeers];  // every device in range, of this group or not
    };

    // name: what the others show, up to kNameBytes characters of ASCII. False: no radio (GetStatus().radio stays
    // false; Now::GetStatus().error says why), or no memory.
    bool Start(const char* name);
    void Stop();
    bool Running();
    // Reads what came and sends what is due. Link's task does it every 5 ms and at once after a change; a firmware need
    // not, and may.
    void Tick();
    Status GetStatus();

    // The user's answer to Status::offer, or a peer chosen from the list (Status::peers), whose user is then asked.
    // Linked once both agreed; a question and a yes without an answer end after kAskMs.
    void Agree(uint32_t peerId);
    void Refuse(uint32_t peerId);
    // Out of the group. Devices still laid on each other are not asked again until they were apart.
    void Leave();

    // This device's part of the shared timeline; everyone in the group follows. Alone they set only its own.
    void SetTempo(uint32_t milliBpm);
    // Beat 0 is kStartLeadMs from now, for everyone; alone it is now.
    void Play();
    void StopPlaying();
    // The beat at a time of esp_timer_get_time, and the time of a beat.
    double BeatAt(int64_t atUs);
    int64_t TimeOf(double beat);

}  // namespace CardenzaHAL::Link

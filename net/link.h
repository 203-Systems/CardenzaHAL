#pragma once

#include <cstddef>
#include <cstdint>

#include "net/link_core.h"

// 203 Link: Cardenzas (and other devices of 203 Systems) near each other share one tempo, one beat and PLAY / STOP,
// over ESP-NOW (net/now.h), with no router and no leader. Two are linked when the users of both say yes: laid on each
// other both are asked, and either may ask a device in range. How it works
// and what goes over the air: docs/LINK.md; the rules themselves, without a board: net/link_core.h.
//
// Link takes Now for itself (its group, its channel), so a firmware uses one or the other. Nothing runs until Start,
// no task of its own ever does: the firmware calls Tick from its loop, about every 10 ms. A loop that stops for a while
// (a project being loaded) costs nothing: the times that count are taken as the frames come.
// Any task may call these but the audio task and interrupts: a lock is held for some microseconds.
namespace CardenzaHAL::Link {

    // It sends low: at full power a board laid on another overdrives its receiver, which then hears nothing at all.
    inline constexpr int8_t kPowerDbm = 7;
    // As loud as two Cardenzas hear each other at that power only when one lies on the other. Measured on two boards
    // (2026-12-28): stacked -12 both ways, the faintest of some thousand frames -19; side by side, the chips 16 cm apart,
    // -25 and -26. Other angles, hands and cases were not measured, which is one more reason to ask.
    inline constexpr int8_t kNearDbm = -18;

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
    // Reads what came and sends what is due.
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

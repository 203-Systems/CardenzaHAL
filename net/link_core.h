#pragma once
// 203 Link: devices near each other share one tempo, one beat and one PLAY / STOP (net/link.h is the board's side of
// it; docs/LINK.md the protocol, for other firmwares and other devices). Pure: no clock, no radio; the tests run
// several of these against each other over a pretend air that delays, loses and doubles.
//
// Nobody is the master, as in Ableton Link: every device says ten times a second what it knows (a beacon), and
// - the clock: every group has one time, the one of its member with the smallest id; the others measure how far
//   theirs is from it (the beacons carry when they were sent and when the others' came: the way there and back) and
//   follow it slowly. When that member goes, the next one's time goes on where it was.
// - the timeline (tempo, where beat 0 was, playing or not) has a revision: a change raises it, the highest one wins.
// - the group: two devices laid on each other hear each other far louder than any others do. Both hearing that for
//   kStackMs joins them: a device in a group before one that is not, one that plays before one that does not.
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace CardenzaHAL::Link {

inline constexpr std::size_t kMaxPeers = 7;
inline constexpr std::size_t kNameBytes = 12;       // of a device's name, zeros after a shorter one
inline constexpr uint32_t kBeaconEveryMs = 100;
inline constexpr uint32_t kGoneMs = 3000;           // not heard for this long: out of range or off
inline constexpr uint32_t kStackMs = 800;           // this near for this long: laid on each other
inline constexpr uint32_t kStartLeadMs = 80;        // PLAY takes effect this much later, so that all have heard it (alone: at once)
inline constexpr double kBeatsPerBar = 4.0;
inline constexpr int64_t kMaxTimeUs = int64_t{1} << 50;  // 35 years: no clock is there, a time past it is not one

struct Timeline {
    uint32_t revision = 0;  // 0: none yet
    uint32_t author = 0;
    uint32_t milliBpm = 120000;
    int64_t beatZeroUs = 0;  // the group's time of beat 0
    bool playing = false;

    bool NewerThan(const Timeline& other) const
    {
        return revision != other.revision ? revision > other.revision : author > other.author;
    }
    double BeatAt(int64_t groupUs) const { return static_cast<double>(groupUs - beatZeroUs) * milliBpm / 60e9; }
    int64_t TimeOf(double beat) const { return beatZeroUs + static_cast<int64_t>(beat * 60e9 / milliBpm); }
};

struct Peer {
    uint32_t id = 0;
    char name[kNameBytes + 1] = {};
    uint32_t group = 0;
    int8_t rssi = -127;       // how loud it is here (the last few, averaged)
    int8_t rssiThere = -127;  // how loud this device is there, as it says
    int64_t heardUs = 0;
    bool near = false;        // laid on this one, both say
};

class Core {
public:
    // nearDbm: as loud as only a device laid on this one is. id is never 0.
    Core(uint32_t id, const char* name, int8_t nearDbm) : id_(id), nearDbm_(nearDbm)
    {
        for (std::size_t i = 0; i < kNameBytes && name != nullptr && name[i] != 0; ++i) name_[i] = name[i];
        timeline_.author = id;
    }

    // ---- What the firmware asks and says. Times are this device's, in microseconds.
    uint32_t Id() const { return id_; }
    uint32_t Group() const { return group_; }
    // In a group and in step with it. Not yet: the first measurement is still to come.
    bool InStep() const { return group_ != 0 && synced_; }
    std::size_t Members() const  // of this group, this device among them; 0: in none
    {
        if (group_ == 0) return 0;
        std::size_t count = 1;
        for (const Slot& slot : slots_) count += slot.peer.id != 0 && slot.peer.group == group_ ? 1 : 0;
        return count;
    }
    std::size_t Peers(Peer* out, std::size_t max) const
    {
        std::size_t count = 0;
        for (const Slot& slot : slots_)
            if (slot.peer.id != 0 && count < max) out[count++] = slot.peer;
        return count;
    }
    const Timeline& Now() const { return timeline_; }
    double BeatAt(int64_t localUs) const { return timeline_.BeatAt(localUs + offsetUs_); }
    int64_t TimeOf(double beat) const { return timeline_.TimeOf(beat) - offsetUs_; }

    // The tempo from here on; the beat goes on where it is.
    void SetTempo(uint32_t milliBpm, int64_t nowUs)
    {
        if (milliBpm < 10000 || milliBpm > 999000 || milliBpm == timeline_.milliBpm) return;
        const double beat = BeatAt(nowUs);
        timeline_.milliBpm = milliBpm;
        timeline_.beatZeroUs = nowUs + offsetUs_ - static_cast<int64_t>(beat * 60e9 / milliBpm);
        Changed();
    }
    // Everybody starts at beat 0, kStartLeadMs from now; a device by itself at once.
    void Play(int64_t nowUs)
    {
        if (timeline_.playing) return;
        timeline_.playing = true;
        timeline_.beatZeroUs = nowUs + offsetUs_ + (Members() > 1 ? int64_t{kStartLeadMs} * 1000 : 0);
        Changed();
    }
    void Stop()
    {
        if (!timeline_.playing) return;
        timeline_.playing = false;
        Changed();
    }
    void Leave()
    {
        group_ = 0;
        synced_ = false;
        inviteId_ = 0;
        for (Slot& slot : slots_) slot.settled = true;  // still laid on it: not joined again until taken off once
    }

    // ---- What goes over the air.
    // Whether a beacon is due: ten times a second, and three quick ones after a change.
    bool BeaconDue(int64_t nowUs) const
    {
        const int64_t every = urgent_ != 0 ? 10000 : int64_t{kBeaconEveryMs} * 1000;
        return nowUs - sentUs_ >= every;
    }
    static constexpr std::size_t kHeadBytes = 63;
    static constexpr std::size_t kEchoBytes = 13;
    static constexpr std::size_t kBeaconBytes = kHeadBytes + kMaxPeers * kEchoBytes;

    std::size_t MakeBeacon(int64_t nowUs, uint8_t (&out)[kBeaconBytes])
    {
        Forget(nowUs);
        sentUs_ = nowUs;
        if (urgent_ != 0) --urgent_;
        if (inviteId_ != 0 && nowUs > inviteUntilUs_) inviteId_ = 0;
        uint8_t* at = out;
        *at++ = 'B';
        *at++ = timeline_.playing ? 1 : 0;
        Put(at, id_, 4);
        Put(at, group_, 4);
        Put(at, inviteId_, 4);
        Put(at, static_cast<uint32_t>(nowUs), 4);
        Put(at, static_cast<uint64_t>(nowUs + offsetUs_), 8);
        Put(at, timeline_.revision, 4);
        Put(at, timeline_.author, 4);
        Put(at, timeline_.milliBpm, 4);
        Put(at, static_cast<uint64_t>(timeline_.beatZeroUs), 8);
        std::memcpy(at, name_, kNameBytes);
        at += kNameBytes;
        *at++ = 0;  // reserved
        *at++ = synced_ || group_ == 0 ? 1 : 0;
        uint8_t& count = *at++;
        count = 0;
        uint8_t* const headEnd = out + kHeadBytes;
        while (at < headEnd) *at++ = 0;
        for (const Slot& slot : slots_)
        {
            if (slot.peer.id == 0) continue;
            Put(at, slot.peer.id, 4);
            Put(at, slot.theirSentUs, 4);
            Put(at, static_cast<uint32_t>(slot.peer.heardUs), 4);
            *at++ = static_cast<uint8_t>(slot.peer.rssi);
            ++count;
        }
        return static_cast<std::size_t>(at - out);
    }

    // A frame, heard at atUs at that loudness. random: any number, for a new group's name.
    void Hear(const uint8_t* data, std::size_t length, int8_t rssi, int64_t atUs, uint32_t random)
    {
        if (length < kHeadBytes || data[0] != 'B') return;
        const uint8_t* at = data + 1;
        const bool playing = (*at++ & 1) != 0;
        const uint32_t id = static_cast<uint32_t>(Get(at, 4));
        const uint32_t group = static_cast<uint32_t>(Get(at, 4));
        const uint32_t invite = static_cast<uint32_t>(Get(at, 4));
        const uint32_t sentUs = static_cast<uint32_t>(Get(at, 4));
        const int64_t groupUs = static_cast<int64_t>(Get(at, 8));
        Timeline theirs;
        theirs.revision = static_cast<uint32_t>(Get(at, 4));
        theirs.author = static_cast<uint32_t>(Get(at, 4));
        theirs.milliBpm = static_cast<uint32_t>(Get(at, 4));
        theirs.beatZeroUs = static_cast<int64_t>(Get(at, 8));
        theirs.playing = playing;
        const uint8_t* const name = at;
        at += kNameBytes + 1;
        const bool inStep = *at++ != 0;
        const std::size_t echoes = *at++;
        if (id == 0 || id == id_ || theirs.milliBpm < 10000 || theirs.milliBpm > 999000) return;
        if (groupUs < -kMaxTimeUs || groupUs > kMaxTimeUs || theirs.beatZeroUs < -kMaxTimeUs || theirs.beatZeroUs > kMaxTimeUs) return;
        if (length < kHeadBytes + echoes * kEchoBytes) return;

        Forget(atUs);
        Slot* slot = SlotFor(id);
        if (slot == nullptr) return;
        Peer& peer = slot->peer;
        const bool isNew = peer.id == 0;
        if (isNew)
        {
            *slot = Slot{};
            peer.id = id;
        }
        if (peer.group != group) slot->samples = 0;  // another time, or it started again and its clock with it
        std::memcpy(peer.name, name, kNameBytes);
        for (char& c : peer.name) c = c != 0 && (c < ' ' || c > '~') ? '?' : c;
        peer.group = group;
        peer.rssi = isNew ? rssi : static_cast<int8_t>((peer.rssi * 3 + rssi) / 4);
        peer.heardUs = atUs;
        slot->theirSentUs = sentUs;

        // Their echo of this device's last beacon: the way there and back.
        int64_t roundTripUs = -1;
        peer.rssiThere = -127;
        const uint8_t* echo = data + kHeadBytes;
        for (std::size_t i = 0; i < echoes; ++i, echo += kEchoBytes)
        {
            const uint8_t* e = echo;
            if (static_cast<uint32_t>(Get(e, 4)) != id_) continue;
            const uint32_t mySentUs = static_cast<uint32_t>(Get(e, 4));
            const uint32_t theirHeardUs = static_cast<uint32_t>(Get(e, 4));
            peer.rssiThere = static_cast<int8_t>(*e);
            // Each half has the two clocks' difference in it, with opposite signs.
            const uint32_t both = (theirHeardUs - mySentUs) + (static_cast<uint32_t>(atUs) - sentUs);
            if (both < 50000) roundTripUs = both;
        }

        Stacked(*slot, playing, atUs, random);
        if (invite == id_ && peer.near && group != 0 && group != group_)
        {
            group_ = group;
            synced_ = false;
            inviteId_ = 0;
            timeline_ = theirs;
            ++joins_;
            for (Slot& other : slots_) other.samples = 0;
        }
        if (group_ == 0 || group != group_) return;
        if (theirs.NewerThan(timeline_)) timeline_ = theirs;
        if (id != Reference() || !inStep || roundTripUs < 0) return;
        Follow(*slot, groupUs + roundTripUs / 2 - atUs, roundTripUs);
    }

    uint32_t Joins() const { return joins_; }      // times this device joined a group or made one: something to show
    int64_t OffsetUs() const { return offsetUs_; }  // the group's time less this device's

private:
    static constexpr std::size_t kSamples = 8;
    struct Slot {
        Peer peer;
        uint32_t theirSentUs = 0;
        int64_t nearSinceUs = 0;
        bool settled = false;  // laid on this one and dealt with, until it is taken off
        std::size_t samples = 0;
        int64_t offset[kSamples] = {};
        int64_t roundTrip[kSamples] = {};
    };

    static void Put(uint8_t*& at, uint64_t value, std::size_t bytes)
    {
        for (std::size_t i = 0; i < bytes; ++i) *at++ = static_cast<uint8_t>(value >> (8 * i));
    }
    static uint64_t Get(const uint8_t*& at, std::size_t bytes)
    {
        uint64_t value = 0;
        for (std::size_t i = 0; i < bytes; ++i) value |= static_cast<uint64_t>(*at++) << (8 * i);
        return value;
    }

    void Changed()
    {
        ++timeline_.revision;
        timeline_.author = id_;
        urgent_ = 3;
        sentUs_ -= int64_t{kBeaconEveryMs} * 1000;
    }

    void Forget(int64_t nowUs)
    {
        for (Slot& slot : slots_)
            if (slot.peer.id != 0 && nowUs - slot.peer.heardUs > int64_t{kGoneMs} * 1000) slot = Slot{};
        // This device's own time is the group's now, as far as it had followed it.
        if (group_ != 0 && Reference() == id_) synced_ = true;
    }

    Slot* SlotFor(uint32_t id)
    {
        Slot* empty = nullptr;
        for (Slot& slot : slots_)
        {
            if (slot.peer.id == id) return &slot;
            if (slot.peer.id == 0 && empty == nullptr) empty = &slot;
        }
        if (empty != nullptr) return empty;
        // Full: the faintest that is not of this group makes room.
        for (Slot& slot : slots_)
            if ((group_ == 0 || slot.peer.group != group_) && (empty == nullptr || slot.peer.rssi < empty->peer.rssi)) empty = &slot;
        if (empty != nullptr) *empty = Slot{};
        return empty;
    }

    uint32_t Reference() const
    {
        // A device that has just joined has no time to give yet.
        uint32_t smallest = synced_ ? id_ : 0xFFFFFFFFu;
        for (const Slot& slot : slots_)
            if (slot.peer.id != 0 && slot.peer.group == group_ && slot.peer.id < smallest) smallest = slot.peer.id;
        return smallest == 0xFFFFFFFFu ? id_ : smallest;
    }

    void Stacked(Slot& slot, bool theyPlay, int64_t nowUs, uint32_t random)
    {
        Peer& peer = slot.peer;
        const int limit = slot.nearSinceUs != 0 ? nearDbm_ - 6 : nearDbm_;  // once near, a little fainter still is
        if (peer.rssi < limit || peer.rssiThere < limit)
        {
            slot.nearSinceUs = 0;
            slot.settled = false;
            peer.near = false;
            return;
        }
        if (slot.nearSinceUs == 0) slot.nearSinceUs = nowUs;
        peer.near = nowUs - slot.nearSinceUs >= int64_t{kStackMs} * 1000;
        if (!peer.near || slot.settled) return;
        slot.settled = true;
        if (group_ != 0 && peer.group == group_) return;
        // Which of the two the other joins: both come to the same answer.
        const int mine = (group_ != 0 ? 2 : 0) + (timeline_.playing ? 1 : 0);
        const int its = (peer.group != 0 ? 2 : 0) + (theyPlay ? 1 : 0);
        if (mine < its || (mine == its && peer.id < id_)) return;
        if (group_ == 0)
        {
            group_ = random != 0 ? random : id_;
            synced_ = true;
            ++joins_;
            if (timeline_.revision == 0) timeline_.revision = 1;
        }
        inviteId_ = peer.id;
        inviteUntilUs_ = nowUs + 3000000;
        urgent_ = 3;
    }

    void Follow(Slot& slot, int64_t offset, int64_t roundTripUs)
    {
        slot.offset[slot.samples % kSamples] = offset;
        slot.roundTrip[slot.samples % kSamples] = roundTripUs;
        ++slot.samples;
        // The quickest way there and back of the last few waited least for the air: the truest.
        const std::size_t count = slot.samples < kSamples ? slot.samples : kSamples;
        std::size_t best = 0;
        for (std::size_t i = 1; i < count; ++i)
            if (slot.roundTrip[i] < slot.roundTrip[best]) best = i;
        const int64_t error = slot.offset[best] - offsetUs_;
        if (!synced_ || error > 20000 || error < -20000) offsetUs_ += error;
        else offsetUs_ += error / 4;
        synced_ = true;
    }

    const uint32_t id_;
    const int8_t nearDbm_;
    char name_[kNameBytes] = {};
    uint32_t group_ = 0;
    bool synced_ = false;
    int64_t offsetUs_ = 0;
    Timeline timeline_;
    Slot slots_[kMaxPeers];
    int64_t sentUs_ = -1000000;
    int urgent_ = 0;
    uint32_t inviteId_ = 0;
    int64_t inviteUntilUs_ = 0;
    uint32_t joins_ = 0;
};

}  // namespace CardenzaHAL::Link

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
//   Who made it says it again every 10 ms until every device of the group shows it in its own beacon, and a device
//   that is told anew what it knows already answers at once: frames get lost (another radio on the channel), a change
//   does not.
// - the group: two devices are linked when both agree to it (Agree), never by themselves. Laid on each other they hear
//   each other far louder than any others do: after kStackMs of that each has a question for its user (Offer), as it has
//   when the other asks. Of the two the one in a group takes the other in, else the one that plays, else the smaller id.
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace CardenzaHAL::Link {

inline constexpr std::size_t kMaxPeers = 7;
inline constexpr std::size_t kNameBytes = 12;       // of a device's name, zeros after a shorter one
inline constexpr uint32_t kBeaconEveryMs = 100;
inline constexpr uint32_t kGoneMs = 3000;           // not heard for this long: out of range or off
inline constexpr uint32_t kStackMs = 800;           // this near for this long: laid on each other
inline constexpr uint32_t kBeaconSpreadMs = 10;     // sooner or later than that, so that nothing regular hits every one
inline constexpr int kQuickBeacons = 3;             // at least this many after a change, kQuickEveryMs apart
inline constexpr uint32_t kQuickEveryMs = 10;
inline constexpr int kBeaconsAtOnce = 3;            // a loop that comes round late makes up for what it missed
inline constexpr uint32_t kPressMs = 1000;          // a change goes on being said until all have it, this long at most
inline constexpr uint32_t kPressFastMs = 200;       // from then on less often
inline constexpr uint32_t kPressSlowEveryMs = 30;
inline constexpr uint32_t kApartMs = 3000;          // not so near for this long: taken off, a question may come again
inline constexpr uint32_t kQuietMs = 60000;         // the same after a question nobody answered: two in one pocket
inline constexpr uint32_t kAskMs = 15000;           // a question, and a yes the other has not answered, last this long
inline constexpr uint32_t kStartLeadMs = 80;        // PLAY takes effect this much later, so that all have heard it (alone: at once)
inline constexpr int kNearHoldDb = 4;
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
    bool asks = false;        // it agrees to be linked with this device
    bool refused = false;     // it said no, some seconds ago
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
        pressing_ = unheard_ = false;
        group_ = 0;
        synced_ = false;
        wantId_ = 0;
        for (Slot& slot : slots_) slot.nearSettled = slot.peer.near;  // still laid on it: no question until taken off once
    }

    // ---- Who is linked with whom: only two that both agree.
    // The device this one's user is to be asked about, 0: none. It was laid on this one (a touch is enough, the
    // question stays), or it asks. A question goes away by itself after kAskMs, and does not come again until the two
    // were apart, or the other asks anew (a minute after a no, or no answer).
    uint32_t Offer(int64_t nowUs)
    {
        for (Slot& slot : slots_)
        {
            const Peer& peer = slot.peer;
            const bool open = peer.id != 0 && peer.id != wantId_ && (group_ == 0 || peer.group != group_) &&
                              (slot.laid || (peer.asks && !slot.askSettled && nowUs >= slot.deafUntilUs));
            if (!open) { slot.offeredUs = 0; continue; }
            if (slot.offeredUs == 0) slot.offeredUs = nowUs;
            if (nowUs - slot.offeredUs < int64_t{kAskMs} * 1000) return peer.id;
            Settle(slot);
            slot.quiet = true;
            slot.deafUntilUs = nowUs + int64_t{kQuietMs} * 1000;
        }
        return 0;
    }
    // Yes: to a question, or from a list of the devices in range, whose user is then asked. Linked once both said it.
    void Agree(uint32_t id, int64_t nowUs)
    {
        Slot* const slot = Find(id);
        if (slot == nullptr || (group_ != 0 && slot->peer.group == group_)) return;
        Settle(*slot);
        slot->refusedUs = slot->deafUntilUs = 0;
        slot->peer.refused = false;
        wantId_ = id;
        wantUntilUs_ = nowUs + int64_t{kAskMs} * 1000;
        if (refuseId_ == id) refuseId_ = 0;
        Soon();
    }
    // No: to a question, or this device's own yes taken back.
    void Refuse(uint32_t id, int64_t nowUs)
    {
        if (Slot* const slot = Find(id); slot != nullptr)
        {
            // Its next asking raises no question for a while: a no is a no.
            if (wantId_ != id) slot->deafUntilUs = nowUs + int64_t{kQuietMs} * 1000;
            Settle(*slot);
        }
        if (wantId_ == id) wantId_ = 0;
        refuseId_ = id;
        refuseUntilUs_ = nowUs + 1000000;
        Soon();
    }
    uint32_t Waiting() const { return wantId_; }  // said yes to, and not linked yet; 0: nobody

    // ---- What goes over the air.
    // Whether a beacon is due: ten times a second, and quick ones after a change. After a loop that came round late more
    // than one is: a firmware sends up to kBeaconsAtOnce, each made anew.
    bool BeaconDue(int64_t nowUs) const { return nowUs >= dueUs_; }
    static constexpr std::size_t kHeadBytes = 63;
    static constexpr std::size_t kEchoBytes = 13;
    static constexpr std::size_t kBeaconBytes = kHeadBytes + kMaxPeers * kEchoBytes;

    std::size_t MakeBeacon(int64_t nowUs, uint8_t (&out)[kBeaconBytes])
    {
        Forget(nowUs);
        sentUs_ = nowUs;
        if (unheard_ && !told_) { told_ = true; toldUs_ = static_cast<uint32_t>(nowUs); }
        if (urgent_ != 0) --urgent_;
        if (pressing_ && pressSinceUs_ < 0) pressSinceUs_ = nowUs;
        SettleChange(nowUs);
        if (pressing_ && nowUs - pressSinceUs_ > int64_t{kPressMs} * 1000) pressing_ = false;
        dueUs_ = NextDue(nowUs);
        if (nowUs > wantUntilUs_) wantId_ = 0;
        if (nowUs > refuseUntilUs_) refuseId_ = 0;
        const bool refusing = refuseId_ != 0;
        uint8_t* at = out;
        *at++ = 'B';
        *at++ = static_cast<uint8_t>((timeline_.playing ? 1 : 0) | (refusing ? 2 : 0));
        Put(at, id_, 4);
        Put(at, group_, 4);
        Put(at, refusing ? refuseId_ : wantId_, 4);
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
        const uint8_t flags = *at++;
        const bool playing = (flags & 1) != 0;
        const uint32_t id = static_cast<uint32_t>(Get(at, 4));
        const uint32_t group = static_cast<uint32_t>(Get(at, 4));
        const uint32_t whom = static_cast<uint32_t>(Get(at, 4));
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
        slot->revision = theirs.revision;
        slot->author = theirs.author;
        peer.rssi = isNew ? rssi : static_cast<int8_t>((peer.rssi * 3 + rssi) / 4);
        peer.heardUs = atUs;
        slot->theirSentUs = sentUs;

        // Their echo of this device's last beacon: the way there and back.
        int64_t roundTripUs = -1;
        bool heardSinceTold = false;
        peer.rssiThere = -127;
        const uint8_t* echo = data + kHeadBytes;
        for (std::size_t i = 0; i < echoes; ++i, echo += kEchoBytes)
        {
            const uint8_t* e = echo;
            if (static_cast<uint32_t>(Get(e, 4)) != id_) continue;
            const uint32_t mySentUs = static_cast<uint32_t>(Get(e, 4));
            const uint32_t theirHeardUs = static_cast<uint32_t>(Get(e, 4));
            peer.rssiThere = static_cast<int8_t>(*e);
            heardSinceTold = told_ && static_cast<int32_t>(mySentUs - toldUs_) >= 0;
            // Each half has the two clocks' difference in it, with opposite signs.
            const uint32_t both = (theirHeardUs - mySentUs) + (static_cast<uint32_t>(atUs) - sentUs);
            if (both < 50000) roundTripUs = both;
        }

        Stacked(*slot, atUs);
        const bool refuses = whom == id_ && (flags & 2) != 0;
        if (refuses)
        {
            slot->refusedUs = atUs;
            if (wantId_ == id) wantId_ = 0;
        }
        peer.refused = slot->refusedUs != 0 && atUs - slot->refusedUs < int64_t{kGoneMs} * 1000;
        peer.asks = whom == id_ && !refuses;
        if (!peer.asks) slot->askSettled = false;
        if (wantId_ == id && group_ != 0 && group == group_) wantId_ = 0;  // done
        if (wantId_ == id && peer.asks) Join(peer, theirs, atUs, random);
        if (group_ == 0 || group != group_) return;
        if (theirs.NewerThan(timeline_))
        {
            timeline_ = theirs;
            pressing_ = false;
            Taken();
            dueUs_ = AtOnce(atUs);
        }
        else if (unheard_ && id == timeline_.author && !timeline_.NewerThan(theirs))
        {
            // Told again by the one who changed it: it goes on until it hears that this device knows.
            if (heardSinceTold) unheard_ = false;
            else if (atUs - sentUs_ >= int64_t{kQuickEveryMs} * 500) dueUs_ = AtOnce(atUs);
        }
        SettleChange(atUs);
        if (id != Reference() || !inStep || roundTripUs < 0) return;
        Follow(*slot, groupUs + roundTripUs / 2 - atUs, roundTripUs);
    }

    uint32_t Joins() const { return joins_; }      // times this device joined a group or made one: something to show
    int64_t OffsetUs() const { return offsetUs_; }  // the group's time less this device's
    // How long this device's last change took until every other of the group was heard to have it; -1: it has not been.
    int32_t ChangeMs() const { return changeMs_; }

private:
    static constexpr std::size_t kSamples = 8;
    struct Slot {
        Peer peer;
        uint32_t theirSentUs = 0;
        uint32_t revision = 0;     // the timeline it had in its last beacon
        uint32_t author = 0;
        int64_t nearSinceUs = 0;
        int64_t lastNearUs = 0;
        bool laid = false;         // was laid on this one, which is still to be answered
        bool quiet = false;        // nobody answered that
        int64_t offeredUs = 0;     // since when its question stands
        int64_t refusedUs = 0;     // when it last said no
        bool nearSettled = false;  // laid on this one and answered, until it is taken off
        bool askSettled = false;   // its own asking answered, until it asks anew
        int64_t deafUntilUs = 0;   // no question for its asking before this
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
        pressing_ = true;
        pressSinceUs_ = -1;
        changeMs_ = -1;
        unheard_ = false;
        Soon();
    }
    void Soon()
    {
        urgent_ = kQuickBeacons;
        dueUs_ = kNow;
    }
    // Another's timeline is this device's now: its author is to hear so.
    void Taken()
    {
        unheard_ = true;
        told_ = false;
    }
    int64_t AtOnce(int64_t nowUs) const { return dueUs_ < nowUs ? dueUs_ : nowUs; }
    int64_t NextDue(int64_t nowUs)
    {
        if (urgent_ == 0 && !pressing_)
        {
            mix_ ^= mix_ << 13;
            mix_ ^= mix_ >> 17;
            mix_ ^= mix_ << 5;
            return nowUs + (int64_t{kBeaconEveryMs - kBeaconSpreadMs} + mix_ % (2 * kBeaconSpreadMs + 1)) * 1000;
        }
        const bool slow = urgent_ == 0 && nowUs - pressSinceUs_ >= int64_t{kPressFastMs} * 1000;
        const int64_t every = int64_t{slow ? kPressSlowEveryMs : kQuickEveryMs} * 1000;
        // A change goes out twice at once: this device's loop may take a while to come round again.
        if (dueUs_ == kNow && pressing_) return nowUs;
        const int64_t missed = nowUs - int64_t{kBeaconsAtOnce - 1} * every;
        return (dueUs_ > nowUs || dueUs_ == kNow ? nowUs : dueUs_ < missed ? missed : dueUs_) + every;
    }
    void SettleChange(int64_t nowUs)
    {
        if (!pressing_) return;
        for (const Slot& slot : slots_)
            if (slot.peer.id != 0 && group_ != 0 && slot.peer.group == group_ &&
                (slot.revision != timeline_.revision || slot.author != timeline_.author)) return;
        pressing_ = false;
        changeMs_ = pressSinceUs_ < 0 ? 0 : static_cast<int32_t>((nowUs - pressSinceUs_) / 1000);
    }

    Slot* Find(uint32_t id)
    {
        for (Slot& slot : slots_)
            if (id != 0 && slot.peer.id == id) return &slot;
        return nullptr;
    }
    static void Settle(Slot& slot)
    {
        slot.nearSettled = slot.nearSettled || slot.peer.near || slot.laid;
        slot.laid = false;
        slot.quiet = false;
        slot.askSettled = slot.askSettled || slot.peer.asks;
        slot.offeredUs = 0;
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

    void Stacked(Slot& slot, int64_t nowUs)
    {
        Peer& peer = slot.peer;
        const int limit = slot.nearSinceUs != 0 ? nearDbm_ - kNearHoldDb : nearDbm_;  // once near, a little fainter still is
        if (peer.rssi < limit || peer.rssiThere < limit)
        {
            slot.nearSinceUs = 0;
            peer.near = false;
            // Two in one pocket shift about: only a while apart is taken off.
            if (nowUs - slot.lastNearUs > int64_t{slot.quiet ? kQuietMs : kApartMs} * 1000) slot.nearSettled = slot.quiet = false;
            return;
        }
        if (slot.nearSinceUs == 0) slot.nearSinceUs = nowUs;
        slot.lastNearUs = nowUs;
        peer.near = nowUs - slot.nearSinceUs >= int64_t{kStackMs} * 1000;
        if (peer.near && !slot.nearSettled && (group_ == 0 || peer.group != group_)) slot.laid = true;
    }

    // Both agreed. Which of the two the other joins: both come to the same answer.
    void Join(const Peer& peer, const Timeline& theirs, int64_t nowUs, uint32_t random)
    {
        const int mine = (group_ != 0 ? 2 : 0) + (timeline_.playing ? 1 : 0);
        const int its = (peer.group != 0 ? 2 : 0) + (theirs.playing ? 1 : 0);
        if (mine > its || (mine == its && id_ < peer.id))
        {
            if (group_ == 0)
            {
                group_ = random != 0 ? random : id_;
                synced_ = true;
                ++joins_;
                if (timeline_.revision == 0) timeline_.revision = 1;
                Soon();
            }
            // This yes stands until the other is in.
            if (wantUntilUs_ < nowUs + 3000000) wantUntilUs_ = nowUs + 3000000;
            return;
        }
        if (peer.group == 0) return;  // it makes one now
        group_ = peer.group;
        synced_ = false;
        wantId_ = 0;
        timeline_ = theirs;
        pressing_ = false;
        Taken();
        ++joins_;
        for (Slot& other : slots_) other.samples = 0;
        Soon();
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
    static constexpr int64_t kNow = INT64_MIN;
    int64_t sentUs_ = -1000000;
    int64_t dueUs_ = kNow;        // the next beacon
    int urgent_ = 0;
    uint32_t mix_ = id_ != 0 ? id_ : 1;
    bool pressing_ = false;       // this device's change, until all have it
    int64_t pressSinceUs_ = -1;   // its first beacon
    int32_t changeMs_ = -1;
    bool unheard_ = false;        // another's change taken over, its author has not been heard to know
    bool told_ = false;           // a beacon said so since, the first at toldUs_
    uint32_t toldUs_ = 0;
    uint32_t wantId_ = 0;  // agreed to; goes out in every beacon
    int64_t wantUntilUs_ = 0;
    uint32_t refuseId_ = 0;
    int64_t refuseUntilUs_ = 0;
    uint32_t joins_ = 0;
};

}  // namespace CardenzaHAL::Link

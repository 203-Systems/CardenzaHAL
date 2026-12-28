// 203 Link (net/link_core.h): several devices with clocks of their own over a pretend air that delays, loses and doubles
// what they say, for minutes of their time.
#undef NDEBUG
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <memory>
#include <random>
#include <utility>
#include <vector>

#include "net/link_core.h"

using namespace CardenzaHAL::Link;

namespace {

constexpr int8_t kNear = -8;

struct World {
    struct Frame {
        int64_t atUs;
        std::size_t to;
        int8_t rssi;
        std::vector<uint8_t> data;
    };
    struct Device {
        std::unique_ptr<Core> core;
        int64_t startUs;  // its clock when the world begins
        double rate;      // its crystal
        bool on = true;
        int64_t nextTickUs = 0;
        int64_t airUs = 0;         // its last frame is out: a radio sends one after the other, in order
        std::vector<Frame> inbox;  // came, and its loop has not come round yet
    };
    std::vector<Device> devices;
    std::vector<Frame> air;
    std::vector<std::vector<int8_t>> loud;
    std::mt19937 random{203};
    double loss = 0;
    bool busy = false;       // the firmwares' loops come round after 10 to 40 ms: a screen is drawn in between
    int jamEveryMs = 0;      // another radio takes the channel: nothing comes through for up to jamMs, about this often
    int jamMs = 0;
    int64_t jammedUntilUs = 0, nextJamUs = 0;
    std::size_t sent = 0;
    int64_t nowUs = 0;

    explicit World(std::size_t count, double lossRate = 0) : loud(count, std::vector<int8_t>(count, -60)), loss(lossRate)
    {
        for (std::size_t i = 0; i < count; ++i)
            devices.push_back({std::make_unique<Core>(static_cast<uint32_t>(100 + i), "CARDENZA", kNear),
                               static_cast<int64_t>(i) * 77777777777 + 5, 1.0 + (static_cast<double>(i) - 1.5) * 20e-6, true,
                               static_cast<int64_t>(i) * 2250, 0, {}});
    }
    int64_t Local(std::size_t i, int64_t worldUs) const
    {
        return devices[i].startUs + static_cast<int64_t>(static_cast<double>(worldUs) * devices[i].rate);
    }
    int64_t Local(std::size_t i) const { return Local(i, nowUs); }
    Core& operator[](std::size_t i) { return *devices[i].core; }
    double Beat(std::size_t i) const { return devices[i].core->BeatAt(Local(i)); }
    void Lay(std::size_t a, std::size_t b, int8_t rssi) { loud[a][b] = loud[b][a] = rssi; }

    void Run(int ms)
    {
        for (const int64_t end = nowUs + int64_t{ms} * 1000; nowUs < end; nowUs += 250)
        {
            if (jamEveryMs != 0 && nowUs >= nextJamUs)
            {
                jammedUntilUs = nowUs + static_cast<int64_t>(random() % (jamMs * 1000));
                nextJamUs = jammedUntilUs + static_cast<int64_t>(random() % (2 * jamEveryMs * 1000));
            }
            for (std::size_t i = 0; i < devices.size(); ++i)
            {
                // A firmware's loop comes round every 10 ms, each at a moment of its own: it reads what came, then sends.
                Device& device = devices[i];
                if (nowUs < device.nextTickUs) continue;
                device.nextTickUs = nowUs + (!busy ? 10000 : 10000 + static_cast<int64_t>(random() % 30000));
                const std::vector<Frame> came = std::exchange(device.inbox, {});
                if (!device.on) continue;
                for (const Frame& frame : came)
                    device.core->Hear(frame.data.data(), frame.data.size(), frame.rssi, Local(i, frame.atUs), random());
                for (int more = 0; more < kBeaconsAtOnce && device.core->BeaconDue(Local(i)); ++more)
                {
                    uint8_t beacon[Core::kBeaconBytes];
                    const std::size_t length = device.core->MakeBeacon(Local(i), beacon);
                    ++sent;
                    // About 1.6 ms at 1 Mbit/s, and now and then a wait for the air.
                    device.airUs = std::max(device.airUs, nowUs) + 1600 + static_cast<int64_t>(random() % 200);
                    if (random() % 4 == 0) device.airUs += static_cast<int64_t>(random() % 6000);
                    for (std::size_t to = 0; to < devices.size(); ++to)
                    {
                        if (to == i || device.airUs < jammedUntilUs || std::uniform_real_distribution<>(0, 1)(random) < loss) continue;
                        const int8_t rssi = static_cast<int8_t>(loud[i][to] + static_cast<int>(random() % 5) - 2);
                        air.push_back({device.airUs, to, rssi, {beacon, beacon + length}});
                        if (random() % 20 == 0) air.push_back({device.airUs + 300, to, rssi, {beacon, beacon + length}});
                    }
                }
            }
            for (std::size_t i = 0; i < air.size();)
            {
                if (air[i].atUs > nowUs) { ++i; continue; }
                devices[air[i].to].inbox.push_back(air[i]);
                air.erase(air.begin() + static_cast<std::ptrdiff_t>(i));
            }
        }
    }
    // The most any two of them are apart, in microseconds, over a while.
    double Apart(const std::vector<std::size_t>& which, int ms)
    {
        double worst = 0;
        for (int i = 0; i < ms / 50; ++i)
        {
            Run(50);
            double low = 1e18, high = -1e18;
            for (std::size_t d : which) { low = std::fmin(low, Beat(d)); high = std::fmax(high, Beat(d)); }
            worst = std::fmax(worst, (high - low) * 60e9 / (*this)[which[0]].Now().milliBpm);
        }
        return worst;
    }
};

// Laid on each other for a moment, then both users say yes.
void Pair(World& world, std::size_t a, std::size_t b)
{
    world.Lay(a, b, -2);
    for (int i = 0; i < 100 && world[a].Offer(world.Local(a)) != world[b].Id(); ++i) world.Run(100);
    assert(world[a].Offer(world.Local(a)) == world[b].Id());
    world.Lay(a, b, -60);
    world.Run(4000);
    assert(world[a].Offer(world.Local(a)) == world[b].Id());
    world[a].Agree(world[b].Id(), world.Local(a));
    for (int i = 0; i < 100 && world[b].Offer(world.Local(b)) != world[a].Id(); ++i) world.Run(100);
    assert(world[b].Offer(world.Local(b)) == world[a].Id());
    world[b].Agree(world[a].Id(), world.Local(b));
    for (int i = 0; i < 30 && (world[a].Group() == 0 || world[a].Group() != world[b].Group()); ++i) world.Run(100);
}
uint32_t Offer(World& world, std::size_t i) { return world[i].Offer(world.Local(i)); }

void TestStacking()
{
    World world(2);
    world.Lay(0, 1, -15);
    world.Run(5000);  // beside each other on a table: no question
    assert(Offer(world, 0) == 0 && Offer(world, 1) == 0 && world[0].Members() == 0);
    Peer peers[kMaxPeers];
    assert(world[0].Peers(peers, kMaxPeers) == 1 && peers[0].id == 101 && !peers[0].near && std::string(peers[0].name) == "CARDENZA");
    world.Lay(0, 1, -2);
    world.Run(400);  // passed over: nothing
    world.Lay(0, 1, -60);
    world.Run(2000);
    assert(Offer(world, 0) == 0);
    // Laid on each other both are asked, and nothing happens until both said yes.
    world.Lay(0, 1, -2);
    world.Run(2000);
    assert(Offer(world, 0) == 101 && Offer(world, 1) == 100 && world[0].Group() == 0);
    world[0].Agree(101, world.Local(0));
    world.Run(2000);
    assert(world[0].Group() == 0 && world[1].Group() == 0 && world[0].Waiting() == 101 && Offer(world, 0) == 0 && Offer(world, 1) == 100);
    assert(world[1].Peers(peers, kMaxPeers) == 1 && peers[0].asks);
    world[1].Agree(100, world.Local(1));
    world.Run(1000);
    assert(world[0].Group() != 0 && world[0].Group() == world[1].Group() && world[0].Members() == 2 && world[1].Members() == 2);
    assert(world[0].InStep() && world[1].InStep() && world[0].Joins() == 1 && world[1].Joins() == 1);
    assert(world[0].Waiting() == 0 && world[1].Waiting() == 0 && Offer(world, 0) == 0 && Offer(world, 1) == 0);
    world.Lay(0, 1, -60);  // taken apart: still linked
    world.Run(5000);
    assert(world[0].Members() == 2);
    // Leaving while laid on it asks nobody again at once; taken off and laid on again does.
    world.Lay(0, 1, -2);
    world.Run(2000);
    world[1].Leave();
    world.Run(5000);
    assert(world[1].Group() == 0 && Offer(world, 1) == 0);
    world.Lay(0, 1, -60);
    world.Run(5000);
    Pair(world, 0, 1);
    assert(world[1].Group() == world[0].Group() && world[1].Members() == 2);
}

// Two that are on in one pocket: one question, nobody answers, nothing is linked, and shifting about asks no more.
void TestPocket()
{
    World world(2);
    int questions = 0;
    bool open = false;
    for (int second = 0; second < 600; ++second)
    {
        world.Lay(0, 1, second % 7 == 3 || second % 60 < 10 ? -30 : -2);
        world.Run(1000);
        const bool now = Offer(world, 0) != 0;
        if (now && !open) ++questions;
        open = now;
        assert(world[0].Group() == 0 && world[1].Group() == 0);
    }
    assert(questions == 1 && !open);
    // One key pressed in there is one yes: still nothing, and it lapses.
    world[0].Agree(101, world.Local(0));
    world.Run(1000);
    assert(Offer(world, 1) == 100);
    for (int i = 0; i < 200; ++i) { world.Run(100); (void)Offer(world, 1); }
    assert(world[0].Waiting() == 0 && Offer(world, 1) == 0 && world[0].Group() == 0 && world[1].Group() == 0);
}

// From the list, across the room; a no, and a yes the second time.
void TestAsking()
{
    World world(3);
    world.Run(1000);
    world[0].Agree(102, world.Local(0));
    world.Run(500);
    assert(Offer(world, 2) == 100 && Offer(world, 1) == 0);
    world[2].Refuse(100, world.Local(2));
    world.Run(500);
    Peer peers[kMaxPeers];
    const std::size_t count = world[0].Peers(peers, kMaxPeers);
    bool refused = false;
    for (std::size_t i = 0; i < count; ++i) refused = refused || (peers[i].id == 102 && peers[i].refused);
    assert(refused && world[0].Waiting() == 0 && Offer(world, 2) == 0 && world[0].Group() == 0 && world[2].Group() == 0);
    // A no is a no for a minute, however often it asks; whoever is asked can still choose it.
    for (int second = 0; second < 57; ++second)
    {
        if (world[0].Waiting() == 0) world[0].Agree(102, world.Local(0));
        world.Run(1000);
        assert(Offer(world, 2) == 0 && world[0].Members() == 0);
    }
    world.Run(20000);
    world[0].Agree(102, world.Local(0));
    world.Run(500);
    assert(Offer(world, 2) == 100);
    world[2].Refuse(100, world.Local(2));
    world.Run(3000);
    world[0].Agree(102, world.Local(0));
    world.Run(500);
    assert(Offer(world, 2) == 0);
    world[2].Agree(100, world.Local(2));
    world.Run(1000);
    assert(world[0].Members() == 2 && world[2].Members() == 2 && world[1].Members() == 0);
    // Two groups meet: the one with the smaller id keeps its own.
    World pairs(4);
    Pair(pairs, 0, 1);
    Pair(pairs, 2, 3);
    assert(pairs[0].Group() != pairs[2].Group());
    Pair(pairs, 0, 2);
    pairs.Run(500);
    assert(pairs[2].Group() == pairs[0].Group() && pairs[0].Members() == 3 && pairs[3].Members() == 1);
    // Taking a yes back.
    pairs[0].Agree(103, pairs.Local(0));
    pairs.Run(300);
    assert(Offer(pairs, 3) == 100);
    pairs[0].Refuse(103, pairs.Local(0));
    pairs.Run(300);
    assert(Offer(pairs, 3) == 0);
}

void TestOneSided()
{
    World world(2);
    world.loud[0][1] = -2;  // only one of the two hears the other that loud
    world.Run(5000);
    assert(Offer(world, 0) == 0 && Offer(world, 1) == 0);
}

// Whatever is lost, a change is not: how many of the others had a PLAY later than its beat (kStartLeadMs), and later than
// the 40 ms more after which the synth waits for the next bar line; nobody misses one, a STOP or a tempo.
void TestChangesHeard(const char* what, double loss, int jamMs, double lateAllowed, double missedAllowed)
{
    World world(3, 0);
    Pair(world, 0, 1);
    Pair(world, 0, 2);
    world.Run(1000);
    world.loss = loss;
    world.busy = true;
    world.jamMs = jamMs;
    world.jamEveryMs = jamMs;
    constexpr int kTimes = 1500;
    int late = 0, missed = 0, slowest = 0, unsure = 0;
    for (int i = 0; i < kTimes; ++i)
    {
        const std::size_t who = static_cast<std::size_t>(i % 3);
        world[who].Play(world.Local(who));
        world.Run(80);
        for (std::size_t to = 0; to < 3; ++to) late += world[to].Now().playing ? 0 : 1;
        world.Run(40);
        for (std::size_t to = 0; to < 3; ++to) missed += world[to].Now().playing ? 0 : 1;
        world.Run(600);
        for (std::size_t to = 0; to < 3; ++to) assert(world[to].Now().playing && world[to].Members() == 3);
        unsure += world[who].ChangeMs() < 0 ? 1 : 0;
        slowest = std::max(slowest, static_cast<int>(world[who].ChangeMs()));
        world[(who + 1) % 3].SetTempo(100000 + static_cast<uint32_t>(i) * 10, world.Local((who + 1) % 3));
        world.Run(600);
        for (std::size_t to = 0; to < 3; ++to) assert(world[to].Now().milliBpm == 100000 + static_cast<uint32_t>(i) * 10);
        world[who].Stop();
        world.Run(600);
        for (std::size_t to = 0; to < 3; ++to) assert(!world[to].Now().playing);
    }
    std::printf("%s: of %d PLAYs %d heard after their beat, %d after 40 ms more; all had it after %d ms at most\n", what, 2 * kTimes, late, missed, slowest);
    assert(late <= lateAllowed * 2 * kTimes && missed <= missedAllowed * 2 * kTimes && unsure <= kTimes / 200);
}

// What it costs: hardly more than the regular beacons, with nothing lost a few frames a change, and no storm of eight
// devices while someone holds the tempo key.
void TestAirTime()
{
    World world(8);
    for (std::size_t i = 1; i < 8; ++i) { Pair(world, 0, i); world.Run(1000); }
    assert(world[0].Members() == 8);
    world.sent = 0;
    world.Run(10000);
    const std::size_t rest = world.sent / 10;
    world.sent = 0;
    for (int i = 0; i < 140; ++i) { world[3].SetTempo(100000 + static_cast<uint32_t>(i) * 1000, world.Local(3)); world.Run(71); }
    const std::size_t held = world.sent / 10;
    world.Run(2000);
    world.sent = 0;
    world[5].Play(world.Local(5));
    world.Run(100);
    std::printf("eight devices: %zu frames a second, %zu while the tempo key is held; %zu in the 0.1 s after PLAY\n", rest, held, world.sent);
    assert(rest <= 90 && held <= 200 && world.sent <= 30);
    // One that is gone is not called for longer than a second.
    World two(2);
    Pair(two, 0, 1);
    two.devices[1].on = false;
    two.sent = 0;
    two[0].Play(two.Local(0));
    two.Run(1500);
    assert(two[0].ChangeMs() < 0 && two.sent <= 65);
    two.Run(3000);
    two.sent = 0;
    two.Run(1000);
    assert(two[0].Members() == 1 && two.sent <= 12);
}

void TestInStep(double loss)
{
    World world(4, loss);
    world[2].SetTempo(97000, world.Local(2));
    world[2].Play(world.Local(2));
    world.Run(3000);
    // The one that plays is the one the others come to, whatever the ids.
    for (std::size_t other : {std::size_t{0}, std::size_t{1}, std::size_t{3}})
    {
        Pair(world, 2, other);
        world.Run(1000);
        assert(world[other].Group() == world[2].Group() && world[other].Now().playing && world[other].Now().milliBpm == 97000);
    }
    assert(world[2].Members() == 4);
    world.Run(3000);
    const double apart = world.Apart({0, 1, 2, 3}, 60000);
    std::printf("in step, %2.0f%% lost: at most %.0f us apart in a minute\n", loss * 100, apart);
    assert(apart < 1500);

    // Anyone changes the tempo; the beat goes on without a jump, and all have it.
    const double before = world.Beat(1);
    world[1].SetTempo(140000, world.Local(1));
    assert(std::fabs(world.Beat(1) - before) < 0.001);
    world.Run(1500);
    for (std::size_t i = 0; i < 4; ++i) assert(world[i].Now().milliBpm == 140000);
    assert(world.Apart({0, 1, 2, 3}, 5000) < 1500);

    // STOP and PLAY from another: all start at beat 0 together, having heard of it before.
    world[3].Stop();
    world.Run(1000);
    for (std::size_t i = 0; i < 4; ++i) assert(!world[i].Now().playing);
    world[0].Play(world.Local(0));
    if (loss == 0)
    {
        world.Run(kStartLeadMs - 10);
        for (std::size_t i = 0; i < 4; ++i) assert(world[i].Now().playing && world.Beat(i) < 0 && world.Beat(i) > -0.1);
    }
    world.Run(1000);
    for (std::size_t i = 0; i < 4; ++i) assert(world[i].Now().playing);

    // The one whose clock all follow goes away: the others play on, in step, without a jump.
    const double wasAt = world.Beat(2);
    const int64_t wasUs = world.nowUs;
    world.devices[0].on = false;
    world.Run(6000);
    assert(world[1].Members() == 3);
    const double went = (world.Beat(2) - wasAt) * 60e9 / 140000 - static_cast<double>(world.nowUs - wasUs);
    assert(std::fabs(went) < 2000);
    assert(world.Apart({1, 2, 3}, 20000) < 1500);
    // And back in range: in the group as before.
    world.devices[0].on = true;
    world.Run(3000);
    assert(world[0].Members() == 4 && world.Apart({0, 1, 2, 3}, 10000) < 1500);
}

// Switched off and on so quickly that the other never missed it: its clock begins again, and with it the group's when it
// has the smallest id. Laid on again the two are in step.
void TestRestart()
{
    World world(2);
    Pair(world, 0, 1);
    world.Run(30000);
    assert(world[0].Members() == 2);
    world.devices[0].core = std::make_unique<Core>(100, "CARDENZA", kNear);
    world.devices[0].startUs = -world.nowUs;
    world.Run(1000);
    assert(world[0].Group() == 0);
    Pair(world, 0, 1);
    assert(world[0].Group() != 0 && world[0].Group() == world[1].Group());
    world[1].Play(world.Local(1));
    world.Run(1000);
    const double apart = world.Apart({0, 1}, 5000);
    assert(world[0].Now().playing && apart < 1500);
}

// Bytes after the echoes are a later version's: passed over. Times no clock has are not taken.
void TestLaterVersions()
{
    World world(2);
    uint8_t beacon[Core::kBeaconBytes] = {};
    const std::size_t length = world[1].MakeBeacon(world.Local(1), beacon);
    std::vector<uint8_t> longer(beacon, beacon + length);
    longer.resize(length + 20, 0xA5);
    Peer peers[kMaxPeers];
    world[0].Hear(longer.data(), longer.size(), -50, world.Local(0), 1);
    assert(world[0].Peers(peers, kMaxPeers) == 1 && peers[0].id == 101);
    World other(2);
    beacon[45] = 0x7F;  // the highest byte of beat 0's time
    other[0].Hear(beacon, length, -50, other.Local(0), 1);
    assert(other[0].Peers(peers, kMaxPeers) == 0);
}

void TestBadFrames()
{
    World world(2);
    std::mt19937 random(7);
    uint8_t beacon[Core::kBeaconBytes];
    world[1].MakeBeacon(world.Local(1), beacon);
    for (int i = 0; i < 200000; ++i)
    {
        uint8_t data[242];
        for (uint8_t& byte : data) byte = static_cast<uint8_t>(random());
        const std::size_t length = random() % (sizeof(data) + 1);
        if (i % 2 == 0) std::memcpy(data, beacon, Core::kHeadBytes);
        if (i % 2 == 0) data[random() % Core::kHeadBytes] = static_cast<uint8_t>(random());
        data[0] = 'B';
        std::unique_ptr<uint8_t[]> exact(new uint8_t[length + 1]);  // a read past the end is one the sanitizer sees
        std::memcpy(exact.get(), data, length);
        world[0].Hear(exact.get(), length, static_cast<int8_t>(random()), world.Local(0) + i * 1000, random());
    }
    assert(world[0].Now().milliBpm >= 10000 && world[0].Now().milliBpm <= 999000);
}

}  // namespace

int main()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);  // what was measured before an assert
    TestStacking();
    TestPocket();
    TestAsking();
    TestOneSided();
    TestAirTime();
    TestChangesHeard("nothing lost, busy loops", 0, 0, 0, 0);
    TestChangesHeard("15% lost", 0.15, 0, 0.005, 0.001);
    TestChangesHeard("50% lost", 0.5, 0, 0.06, 0.006);
    TestChangesHeard("jammed for up to 40 ms half of the time", 0.05, 40, 0.08, 0.01);
    TestInStep(0);
    TestInStep(0.1);
    TestInStep(0.3);
    TestRestart();
    TestLaterVersions();
    TestBadFrames();
    std::puts("link: ok");
}

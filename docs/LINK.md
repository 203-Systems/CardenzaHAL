# 203 Link: devices that play together

[简体中文](LINK.zh-CN.md)

[`net/link.h`](../net/link.h) gives 203 devices near each other one tempo, one beat and one PLAY / STOP. Lay two on each other, say yes on both, and they are linked; take them apart and they stay linked, as long as they hear each other. It runs over ESP-NOW ([`net/now.h`](../net/now.h)): no router, no cable, no USB endpoint.

It is off until a firmware calls `Link::Start()`, and not linked into one that never does.

```cpp
#include "net/link.h"
namespace Link = CardenzaHAL::Link;

Link::Start("SYNTH 1");                       // while no sound plays: the radio's start takes up to 50 ms
// from the firmware's own loop:
const Link::Status link = Link::GetStatus();  // members, timeline (tempo, playing), peers
// in the sequencer: when does the next sixteenth fall, on this device's clock (esp_timer_get_time)?
const int64_t at = Link::TimeOf(nextSixteenth / 4.0);

Link::Play();            // everyone, at beat 0
Link::StopPlaying();     // everyone
Link::SetTempo(97500);   // everyone, thousandths of a BPM; the beat goes on where it is
Link::Leave();           // out of the group

// linking: a question for the user, or a device they choose from the list
if (link.offer != 0) { /* "Link with ...?" */ Link::Agree(link.offer); /* or Link::Refuse(link.offer) */ }
Link::Agree(link.peers[i].id);                // asks its user; link.waiting until they answer
```

## How it behaves

As Ableton Link: nobody is the master.

- **Tempo**: whoever changes it last sets it for all.
- **PLAY**: everyone starts at beat 0 together, 80 ms after the key (so that all have heard it); a device by itself at once. A device that comes into a group that plays starts on the next bar line (a bar is 4 beats).
- **STOP**: everyone. A firmware may keep PLAY and STOP to itself and only follow tempo and beat; it then starts on the shared bar line.
- **Linking**: only when the users of both agree (`Agree`), never by itself. There are two ways to the question (`Status::offer`):
  - Laying the two on each other: both hear the other as loud as only stacked devices do (`kNearDbm`) for 0.8 s, and both are asked. A touch is enough, the question stays.
  - From the list (`Status::peers`): `Agree` on one asks the other, across the room too.
- **Not by accident**: a question goes away after 15 s. After an answer it comes again only once the two were apart for 3 s, after none only once they were apart for a minute, so two that are on in one pocket ask once and then keep quiet. A device that got a no, or no answer, can ask the same one again only after a minute; the one asked can choose it from its own list at any time. How loud a device is depends on the angle, hands and cases as well as on the distance, which is why it only asks.
- Of the two, the one in a group takes the other in, else the one that plays, else the one with the smaller id.
- **Leaving**: `Leave`, or 3 s without being heard. When the device whose clock the group follows goes, the time goes on.
- A device that was switched off is linked anew.
- Up to 8 devices.

| Two Cardenzas at 17 dBm (2026-12-28) | |
| --- | --- |
| stacked | about -1 dBm (-6 measured at 13 dBm, +2 at 20) |
| side by side, the two chips about 16 cm apart | -15 to -17 dBm |
| 5 m apart in a room, one on a power bank | -53 to -59 dBm |

## When frames get lost

The channel is shared with every Wi-Fi around. Over 40 minutes at 5 m 7% of the frames were lost at 17 dBm (25% in the worst 10 s, never more than 4 in a row) and 16% at 7 dBm (46%, up to 8 in a row), with the boards unmoved. So nothing here counts on a single frame:

- What does not change is said ten times a second.
- **A change** (tempo, PLAY, STOP) goes out twice at once and then every 10 ms until every device of the group shows it in its own beacon. A device that takes one over says so at once, and again as long as the one who made it has not heard. `Status::changeMs` is how long the last one took.
- Hearing and speaking have a task of their own, above a firmware's user interface (priority 8, core 0, its 4 KB stack in PSRAM when there is some): a firmware busy loading a project stays linked. A turn that comes late is made up for, up to 3 beacons at once.
- A PLAY has 80 ms to arrive. Take one that comes a little late too: Cardenza Synth starts up to 40 ms after a bar line and catches up, and waits for the next one only after that.

| `tests/link_test.cpp`: three devices, loops of 10 to 40 ms, 3000 PLAYs heard by another | after their beat | more than 40 ms after |
| --- | --- | --- |
| nothing lost | 0 | 0 |
| 15% lost | 2 | 0 |
| 50% lost | 99 | 8 |
| the channel taken for up to 40 ms at a time, half of the time | 167 | 14 |

No change was missed in any of them, and the devices' beats stayed well under 1 ms apart with 30% lost.

## The protocol

For firmwares without this HAL (Matrix OS, others). ESP-NOW broadcasts at 1 Mbit/s on channel 1 at 17 dBm, not encrypted; every number little-endian. A frame that is too short, or whose tempo is outside 10 to 999 BPM, is dropped.

Header, 8 bytes: `43 4E 01 00`, then the FNV-1a hash (32 bit) of the text `203Link`.

Beacon, every 90 to 110 ms (at random, so that nothing regular hits every one), and quick ones after a change (below):

| Bytes | |
| --- | --- |
| 1 | `42` (B) |
| 1 | bit 0: playing; bit 1: the id below is refused |
| 4 | the sender's id: the last four bytes of its Wi-Fi address, the first of them highest; never 0 |
| 4 | its group, 0: none |
| 4 | the id it agrees to be linked with (bit 1: says no to, for 1 s), 0: nobody |
| 4 | when this was sent, on its own clock (us, low 32 bits) |
| 8 | the same moment in the group's time (us) |
| 4 | the timeline's revision |
| 4 | the id that made that revision |
| 4 | tempo, thousandths of a BPM |
| 8 | the group's time of beat 0 (us) |
| 12 | its name, ASCII, zeros after a shorter one |
| 1 | 0 |
| 1 | 1: it knows the group's time |
| 1 | how many echoes follow, 0 to 7 |
| 2 | 0 |

That is 63 bytes. Then an echo, 13 bytes, for every device it hears: that device's id (4), the sent time in its last beacon (4), when that came on this device's clock (4, us, low 32 bits), how loud (1, signed, dBm).

- **Joining**: a device takes another's group only when both name each other here and that group is not 0. The one that stays (in a group, else playing, else the smaller id) makes a group when it has none and names the other until it sees it in there.
- **Timeline**: the highest revision counts, the higher author id when two are equal. A change raises the revision by one.
- **After a change** its author sends a beacon every 10 ms (every 30 ms after 0.2 s) until the last beacon of every device of the group has that revision and author, for 1 s at most and three times at least. Whoever takes a newer timeline over sends a beacon at once. When a beacon of the author then still echoes an older one of its beacons (or none), it sends one more.
- **Group time**: the clock of the group's member with the smallest id. The others work out how far theirs is from it from the echoes (half the difference of the two ways), take the quickest of the last few round trips, and follow it slowly; more than 20 ms off, at once.
- **Later versions** may add bytes after the echoes: pass over them. A time more than 2^50 us from 0 is none: drop the frame.
- **New frame types** take another first byte than `B`; a device drops those it does not know.

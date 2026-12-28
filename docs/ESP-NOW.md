# ESP-NOW: boards talking to each other

[简体中文](ESP-NOW.zh-CN.md)

[`net/now.h`](../net/now.h) sends small messages straight from one Cardenza to others over the 2.4 GHz radio: no router, no pairing, no connection. For a shared tempo, notes, a pattern, a game's moves. Other Espressif chips can take part (`Config::raw`); phones and computers cannot.

It is off until a firmware calls `Now::Start()`, and a firmware that never calls it links nothing of it.

```cpp
#include "net/now.h"
namespace Now = CardenzaHAL::Now;

if (Now::Start() != Now::Result::Ok) { /* the radio is taken, or no memory */ }

struct Beat { uint32_t position; uint16_t bpm; } beat{96, 120};
Now::Broadcast(&beat, sizeof(beat));          // everyone running this firmware on the channel

Now::Message message;
while (Now::Receive(message))                 // from the firmware's own loop; Receive(message, 100) waits
    if (message.length == sizeof(Beat)) { /* message.data, message.from, message.rssi */ }

Now::Send(message.from, "ok", 2);             // to one board: acknowledged, repeated when lost
Now::Stop();
```

[`examples/esp_now`](../examples/esp_now): a key held on one board lights on all of them.

## What to know

- **Size**: `kMaxData`, 242 bytes a message (250 with `raw`). ESP-NOW 1.0's limit, which ESP-IDF 5.3 has.
- **Delivery**: `Send` to one address is acknowledged by the other radio and repeated, and can still be lost; `Broadcast` goes out once. A message may come twice. Send the state ("position 96"), not the change ("one step on"), and say it again now and then. `GetStatus()` counts `delivered`, `lost`, `received`, `dropped` (the queue was full) and `foreign`.
- **Groups**: a message starts with 8 bytes that name its group, by default the firmware's name, so two firmwares never read each other's. This sorts messages, it does not protect them.
- **Keys**: `AddPeer(address, key)` on both boards with the same 16 bytes encrypts what they send each other (6 such peers at most, 19 in all). Broadcasts are never encrypted: treat what comes as input from a stranger, and check its length.
- **Tasks**: call it from any task, not from an interrupt and not from the audio task. `Send` never waits for Net; `Start` and `Stop` do.

## How loud

`Config::powerDbm`, 2 to 20 (the default). Two boards laid on each other are too close for full power: at 20 dBm one of the two heard none of 400 messages, at 13, 7 and 2 dBm all of them (at -12, -17 and -24 dBm). A firmware whose boards are used side by side or stacked sends at 7.

## One channel

The radio is on one channel at a time, and boards hear each other only on the same one.

| | The channel |
| --- | --- |
| Now alone | `Config::channel` (1 by default) |
| Net or the community presence service connected | the router's; `GetStatus().sharesWifi` is true |

So a board on a router and one that is not usually **do not hear each other**, and nothing reports it. All on the same router works, and so does none of them connected (`Presence::Enable(false)`, or `CONFIG_CARDENZA_HAL_PRESENCE=n`). The presence service is on by default and connects about 10 seconds after the start on a board the Launcher bound to the community.

## Beside the other protocols

| | |
| --- | --- |
| USB (MIDI, audio, HID, WebUSB, camera) | No conflict. ESP-NOW uses no USB endpoint. |
| Net, presence (Wi-Fi) | The same radio. Now steps aside while Net joins or leaves a network (`Send` says `Away`, for up to Net's timeout) and comes back by itself with its peers. While both are up, Wi-Fi's modem sleep is off, because a sleeping radio misses messages: more power. When presence lets go of Wi-Fi to give RAM back (`Activity::Quiet`), the radio stays up for Now; `Now::Stop()` gives that RAM back. |
| Bluetooth | The HAL does not use it. A firmware that turns it on shares the radio's time with it (ESP-IDF's coexistence). |
| A firmware's own `esp_wifi_init` | One owner: `Start` answers `Failed`. Use ESP-IDF's `esp_now.h` there. |
| Sound | The Wi-Fi task runs on core 0 at priority 23. The radio's first start in a run calibrates it and keeps core 0 busy for a moment: start Now before sound plays. |

## Cost

Measured on two boards and with ESP-IDF 5.3.5 (2026-12-28):

| | |
| --- | --- |
| Linked | about 354 KB more in the image and 20 KB more static internal RAM than without any Wi-Fi; beside a firmware that has Net already, about 15 KB and 0.7 KB |
| Started | 22 KB of internal RAM until `Stop`. The first `Start` in a run takes about 50 ms (the radio is calibrated), a later one 14 to 18 ms, on the task that calls it |
| Ten broadcasts a second and as many received, beside a synth that keeps both cores busy, 44 routers around | 2 to 3% of a core |

The queue is about 260 bytes a message, in PSRAM when there is some. The options to use are [`examples/launcher_net/sdkconfig.defaults`](../examples/launcher_net/sdkconfig.defaults).

The web simulator has no radio: the API is there and `Start` answers `Failed`.

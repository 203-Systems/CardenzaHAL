# ESP-NOW：板子之间直接通信

[English](ESP-NOW.md)

[`net/now.h`](../net/now.h) 让一台鸣片通过 2.4 GHz 射频直接给别的鸣片发小消息：不用路由器，不用配对，不用建立连接。适合同步速度、音符、Pattern、游戏里的一步。别的乐鑫芯片也能加入（`Config::raw`）；手机和电脑不能。

固件调用 `Now::Start()` 之前它是关的；从不调用它的固件不会链接它的任何代码。

```cpp
#include "net/now.h"
namespace Now = CardenzaHAL::Now;

if (Now::Start() != Now::Result::Ok) { /* 射频被占用，或内存不够 */ }

struct Beat { uint32_t position; uint16_t bpm; } beat{96, 120};
Now::Broadcast(&beat, sizeof(beat));          // 发给这个信道上运行同一固件的所有板子

Now::Message message;
while (Now::Receive(message))                 // 在固件自己的循环里取；Receive(message, 100) 会等
    if (message.length == sizeof(Beat)) { /* message.data、message.from、message.rssi */ }

Now::Send(message.from, "ok", 2);             // 发给一台：对方会确认，丢了会重发
Now::Stop();
```

[`examples/esp_now`](../examples/esp_now)：在一台上按住一个键，所有板子上的这个键都亮。

## 要知道的

- **大小**：一条消息最多 `kMaxData`，242 字节（`raw` 时 250）。这是 ESP-NOW 1.0 的上限，ESP-IDF 5.3 就是这一版。
- **送达**：`Send` 发给一台时对方射频会确认，丢了会重发，但仍可能丢；`Broadcast` 只发一次。一条消息可能收到两遍。所以要发状态（"位置 96"），不要发变化（"前进一步"），并且隔一会儿再说一遍。`GetStatus()` 会数 `delivered`、`lost`、`received`、`dropped`（队列满了）和 `foreign`。
- **分组**：每条消息开头 8 个字节写着它属于哪个组，默认是固件的名字，所以两个不同的固件不会读到对方的消息。这只是分拣，不是保护。
- **密钥**：两台板子互相 `AddPeer(address, key)`，用同样的 16 个字节，它们之间的消息就加密（最多 6 台这样的，总共最多 19 台）。广播从不加密：收到的内容要当成陌生人的输入，先检查长度。
- **任务**：任何任务都能调用，中断和音频任务里不要调用。`Send` 从不等 Net；`Start` 和 `Stop` 会等。

## 发射功率

`Config::powerDbm`，2 到 20，默认 17。不用 20：测过的两台鸣片里，有一台在 20 dBm 时发出的消息另一台几乎一条也读不出来，叠着、相距 16 厘米和 5 米都是；19 dBm 时偶尔比另一台差，17 及以下和另一台一样正常（2026-12-28）。

## 只有一个信道

射频同一时间只在一个信道上，板子只有在同一个信道上才听得到对方。

| | 信道 |
| --- | --- |
| 只有 Now | `Config::channel`（默认 1） |
| Net 或社区在线服务连着网 | 路由器的信道；`GetStatus().sharesWifi` 为 true |

所以一台连着路由器、另一台没连时，通常**互相听不到，而且不会有任何报错**。都连同一个路由器可以，都不连也可以（`Presence::Enable(false)` 或 `CONFIG_CARDENZA_HAL_PRESENCE=n`）。社区在线服务默认是开的：启动器绑定过社区的板子，开机约 10 秒后就会连网。

## 和其他协议的关系

| | |
| --- | --- |
| USB（MIDI、音频、HID、WebUSB、画面流） | 不冲突。ESP-NOW 不占 USB 端点。 |
| Net、社区在线（Wi-Fi） | 同一个射频。Net 连网或断网时 Now 让开（`Send` 返回 `Away`，最长到 Net 的超时），之后带着原来的对端自己回来。两者同时开着时关闭 Wi-Fi 的省电睡眠，因为睡着的射频会漏消息，所以更耗电。在线服务为了还内存而放开 Wi-Fi 时（`Activity::Quiet`），射频仍为 Now 开着；`Now::Stop()` 才会把这部分内存还回来。 |
| 蓝牙 | HAL 没有用它。固件自己打开时，两者分享射频的时间（ESP-IDF 的共存机制）。 |
| 固件自己调用 `esp_wifi_init` | 射频只能有一个主人：`Start` 返回 `Failed`。这种固件直接用 ESP-IDF 的 `esp_now.h`。 |
| 声音 | Wi-Fi 任务在核 0 上，优先级 23。每次开机后射频第一次启动要校准，会占住核 0 一会儿：在出声之前启动 Now。 |

## 开销

用两台板子和 ESP-IDF 5.3.5 量的（2026-12-28）：

| | |
| --- | --- |
| 链接进固件 | 比完全没有 Wi-Fi 的固件多约 354 KB 镜像、20 KB 静态内部内存；固件本来就有 Net 时，只多约 15 KB 和 0.7 KB |
| 启动以后 | 占 22 KB 内部内存，`Stop` 后还回来。开机后第一次 `Start` 约 50 ms（射频要校准），之后每次 14 到 18 ms，占用调用它的那个任务 |
| 每秒广播十次、也收十次，同时合成器把两个核都用满，周围有 44 个路由器 | 一个核的 2% 到 3% |

队列每条消息约 260 字节，有 PSRAM 时放在 PSRAM。配置选项用 [`examples/launcher_net/sdkconfig.defaults`](../examples/launcher_net/sdkconfig.defaults)。

网页模拟器没有射频：接口都在，`Start` 返回 `Failed`。

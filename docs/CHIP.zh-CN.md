# 芯片：一台设备是谁、由什么组成

[`chip/chip.h`](../chip/chip.h)，2026-12-28 起（用户：“我们的HAL里面应该把获取芯片相关的信息给它完善好，比如说我们的UUID等等，这些机器自己配置的信息，要完整完善好。而且确保它是一个底层。”）。
[English](CHIP.md)

一块板子能说出的关于自己的一切都在这里：ID、地址、芯片型号和版本、闪存和 PSRAM、eFuse 锁住了什么、为什么启动、跑多快、多热。

```cpp
#include "chip/chip.h"

const CardenzaHAL::Chip::Info& chip = CardenzaHAL::Chip::Get();
char id[CardenzaHAL::Chip::kIdTextBytes];
CardenzaHAL::Chip::IdText(chip.id, id);                 // "cde06831-1142-5590-0102-030405060708"
printf("%s, %s, %u MB flash, %u MB PSRAM\n", id, chip.part, chip.flashBytes >> 20, chip.psramBytes >> 20);
```

`CardenzaHAL::Init` 最先读它，只读一次；之后 `Get()` 只是把结果返回，任何任务都可以调用。在 `Init` 之前就要用的固件，要从栈在内部内存的任务里调用（`app_main` 就是）：第一次读取要直接问闪存芯片，那时缓存是关着的。

## 它是谁

| | 是什么 | 用来做什么 |
| --- | --- | --- |
| `id`（128 位） | 乐鑫烧进芯片的唯一 ID（eFuse `OPTIONAL_UNIQUE_ID`）。`IdText` 按 UUID 的样子写出来，一位都不改，所以里面没有 UUID 版本号。没有烧这个 ID 的芯片，用十个零字节加 MAC 代替（`idFromChip` 为 false） | 固件里区分设备：给某一台做的文件或设置 |
| `mac` | 出厂 MAC 地址（eFuse）。`MacText` 写成 USB 序列号的样子 | 和电脑看到的对上：USB 序列号、`203cli board info` 的 `chip.mac`、ROM 下载模式和 203 Launcher 显示的都是它 |
| `flashUniqueId` | 闪存芯片自己的编号；没有 ESP-IDF 能读的编号时是 0 | 板上是哪一颗闪存：换过闪存的板子 `id` 不变，这个会变 |

这三个在任何固件下、擦掉闪存之后、任何 USB 模式里都一样。无线实际发出去的地址是 `Address(Network::WifiStation, mac)` 这一组：MAC 加上 ESP-IDF 的偏移，或者固件用 `esp_base_mac_addr_set` 设的地址。

ID 永远指着某个人的那一台设备。没有告诉用户就不要把它发到任何地方，也不要拿它当密码：板子上的每个固件、它插过的每台电脑都读得到。

## 它由什么组成

| | |
| --- | --- |
| `part` | 芯片的销售型号：鸣片上是 `ESP32-S3R2` |
| `revisionMajor`、`revisionMinor`；`calibrationMajor`、`calibrationMinor` | 芯片版本；出厂校准数据的版本 |
| `cores`、`wifi`、`bluetooth` | |
| `flashBytes` | 固件看到的闪存大小，由镜像头声明；用 Launcher 0.3.3 或更早版本刷的板子是 8 MB |
| `flashChipBytes` | 闪存芯片自己说的大小：每台鸣片都是 16 MB |
| `flashId`、`FlashMaker(flashId)` | 闪存芯片的 JEDEC ID 和厂家 |
| `psramBytes` | 正在用的 PSRAM；固件没开 PSRAM 时是 0 |
| `packageFlashBytes`、`packagePsramBytes` | 芯片封装里自带的存储，和固件用不用无关 |

`secureBoot`、`flashEncrypted`、`downloadMode`、`usbJtag` 说明 eFuse 锁住了什么。鸣片什么都没锁：前两个是 false，后两个是 true。`downloadMode` 为 false 的板子再也不能用 USB 刷机。

## 此刻

- `CpuMhz()`。
- `Temperature(celsius)`：芯片自己的温度，比室温高大约 10 到 20 度，误差几度。它占用传感器、读一次、再还回去（约 3 ms）；别的驱动正在用传感器时返回 false。
- `ResetName(esp_reset_reason())` 和 `WakeupName(esp_sleep_get_wakeup_cause())`：板子为什么启动，用词和开发通道一致（[usb-dev.md](usb-dev.md)）。

固件自己的信息（名字、版本、构建）不归芯片管：用 `esp_app_get_description()` 和 [`cmake/firmware_info.cmake`](../cmake/firmware_info.cmake)。

## 最底层

`chip/` 只用 ESP-IDF，不用 HAL 里任何别的模块；别的模块需要这些信息时都来问它：USB 序列号、系统菜单的“关于”、开发通道的 `INFO`、ESP-NOW、USB 网络。所以一台设备在哪里都是同一个身份。`tests/chip_layer_test.py` 守着这两条：`chip/` 里的文件包含了别的模块，或者别的模块自己去读 MAC、eFuse、闪存大小，测试就失败。`chip/text.h`（这些信息怎么写、代码是什么意思）连 ESP-IDF 都不需要，电脑端工具和模拟器可以直接用。

在[网页模拟器](../README.zh-CN.md#网页模拟器)里，芯片是一台鸣片的，用模拟器的地址，没有自己的 ID。

# HAL 里有什么、各占多少、怎样不带上它

[English](FEATURES.md)

所有功能的一张清单，给决定“固件里带什么”的人或 AI 看。每个功能怎么用在 [README](../README.zh-CN.md) 里，这一页只讲怎么选。

**先看这几句**

1. 没有理由就不要动默认设置。理由只有两个：固件太大，或者内部内存不够。
2. 真不够时，第一个看**社区在线**：只有它特别大，而且默认是开的。一个小固件不带它 0.60 MB，带上它 1.21 MB。
3. USB 自动启动、连续崩溃后回到启动器，这两个永远不要关：关了以后固件一坏，就只能靠人拿着板子去救。
4. 没有调用的库不占任何空间（采样、麦克风、Wi-Fi、203 Link）：编译时自动不带，不用去关。

开关是工程 `sdkconfig.defaults` 里的一行，例如 `CONFIG_CARDENZA_HAL_PRESENCE=n`。已经生成过的 `sdkconfig` 优先于它：要么在那里也改（`idf.py menuconfig`，CardenzaHAL），要么删掉生成的 `sdkconfig` 重新编译。

**数字说明。** 单位 KB：固件大小（闪存）和固定占用的内部内存。没有另外说明的，都来自一个示例工程的链接结果（其余默认、社区在线关闭；ESP-IDF 5.3.5，默认优化 `-Og`，2026-12-28；“芯片身份”是那之后才加的）。它们用来看谁大谁小，您的固件会差百分之几。板子给一个固件 6.56 MB，`app_main` 时内部内存约 300 KB，所以**先不够用的通常是内部内存**。

## 默认带上，可以去掉

| 功能 | 用户得到什么 | 闪存 | 内部内存 | 去掉它 | 去掉后少了什么 |
| --- | --- | --- | --- | --- | --- |
| **社区在线**（`net/presence.h`） | 固件运行时（板子绑定了账号、有 Wi-Fi）：网站显示设备在线，能收到网站发来的固件，截图马上上传，时间自动对准 | **610** | 固定 **20～23**，一个 8 KB 的任务，连着 Wi-Fi 时再加约 30～38 | `CONFIG_CARDENZA_HAL_PRESENCE=n`；运行中用 `Presence::Enable(false)` | 网站会说这个固件不支持在线。打开启动器时照样能收固件，插 USB 线在任何固件里都能装。截图先留在卡上，回到启动器后上传；除非固件自己对时，文件名是 `shot-0001_…` 而不是日期 |
| **系统菜单**（`system/menu.h`）：HOME | 回启动器、重启、关机、板子的设置 | 21，另有 20 是和截图共用的画图和字模 | 0.4，和截图共用一个 5 KB 的任务 | `CONFIG_CARDENZA_HAL_SYSTEM_MENU=n` | 每个用户都认识的出口。给别人用的固件**请保留** |
| **截图**（`screenshot/screenshot.h`）：HOME + 空格 | 把屏幕存成图片放到卡上 | 9，另有约 6 是两个功能的按键判断 | 0.3；截图那一刻用 97 KB，优先用 PSRAM | `CONFIG_CARDENZA_HAL_SCREENSHOT=n` | 这两个键在您的固件里没反应。**请保留**：所有固件都一样 |
| **开发通道**（[`usb-dev.md`](usb-dev.md)）：`203cli board` | 主要给开发者：在电脑上看上次崩溃、内存、文件，按键和截图，不用人守着板子；网站也靠它用线读取截图 | 15～20 | 0.1～0.4；有人问时才有一个 6 KB 的任务 | `CONFIG_CARDENZA_HAL_USB_DEV=n` | 您和 AI 在板子上找问题的工具 |
| **USB 音频** | 电脑录固件的声音，也能向它播放 | 5 | 4 | `CONFIG_CARDENZA_HAL_USB_AUDIO=n` | USB 上没有声音。没有声音的固件很适合去掉 |
| **USB MIDI** | 和电脑互发音符 | 1.3 | 0.8 | `CONFIG_CARDENZA_HAL_USB_MIDI=n` | MIDI。很小，不值得为省空间去掉 |
| **USB HID** | 键盘、媒体键、手柄 | 3 | 0.3 | `CONFIG_CARDENZA_HAL_USB_HID=n` | 同上 |
| **WebUSB** | 网站不装驱动就能找到设备 | 2 | 1 | `CONFIG_CARDENZA_HAL_USB_WEBUSB=n` | 网站连接设备最方便的一条路 |
| **USB 自动启动** | 不管固件在做什么，网站和 `203cli` 都能找到板子、给它装固件 | USB 本身：连同上面几种共 38 | 连同上面几种共 11，一个 4 KB 的任务 | `CONFIG_CARDENZA_HAL_USB_AUTOSTART=n` | **请保持打开。** 想换种类用 `USB::Init(config)` |
| **连续崩溃后回到启动器** | 启动后 15 秒内连续崩溃三次，板子就打开启动器，不再进这个固件 | 0.3 | 几乎没有 | `CONFIG_CARDENZA_HAL_CRASH_LOOP_LAUNCHER=n` | **请保持打开** |

MIDI、HID、WebUSB 各自都带着电脑用来认出板子的通道。三个都关掉时，HAL 会自动加一个 USB 串口代替。

## 默认不带，可以加上

| 功能 | 用来做什么 | 占用 | 加上它 |
| --- | --- | --- | --- |
| **U 盘**（`usb/drive.h`） | 电脑把 SD 卡当磁盘用 | 内部内存 4 KB；借出卡时一个 6 KB 的任务 | `CONFIG_CARDENZA_HAL_USB_DRIVE=y`，再调用 `USB::Drive::Share()` |
| **画面流**（`usb/camera.h`） | 一个像素不差的屏幕画面，录教程、直播用 | 电脑打开之前不占；打开后 PSRAM 130 KB、一个 3.5 KB 的任务 | `CONFIG_CARDENZA_HAL_USB_CAMERA=y`，再调用 `USB::Camera::Enable(true)` |
| **USB 网络**（`usb/network.h`） | 板子当网卡 | 内部内存约 7 KB，闪存 3 KB；没有别的功能用到 lwIP 时再加约 70 KB 闪存 | `CONFIG_CARDENZA_HAL_USB_NETWORK=y`，再调用 `USB::Network::Start` |
| **USB 串口** | 把控制台变成串口 | 内部内存 2 KB，两个 USB 端点 | `CONFIG_CARDENZA_HAL_USB_SERIAL=y` |
| **HOME 的任务放进 PSRAM** | 省回 5 KB 内部内存 | 不占；先读这个选项的说明（它调用的代码不能写闪存） | `CONFIG_CARDENZA_HAL_SYSTEM_MENU_PSRAM_STACK=y`，同时 `CONFIG_SPIRAM_ALLOW_STACK_EXTERNAL_MEMORY=y` |

U 盘、画面流、USB 网络都要从别的种类那里拿走一个 USB 端点（[`usb/usb.h`](../usb/usb.h) 写着谁让位）：不要一次全加上。

## 不调用就不占

| 库 | 做什么 | 用到时 |
| --- | --- | --- |
| **采样**（`sample/sample.h`） | 读取 WAV、AIFF、FLAC、MP3、Ogg Vorbis | WAV 和 AIFF 是 28 KB 闪存。其余的不需要就用各自的选项去掉：`CONFIG_CARDENZA_HAL_SAMPLE_FLAC=n`（61～77 KB）、`…_MP3=n`（27～29 KB）、`…_VORBIS=n`（35～38 KB） |
| **Wi-Fi 与 HTTPS**（`net/net.h`） | 固件自己通过启动器存的网络上网 | 就是社区在线的那 610 KB，两个一起用也只算一次 |
| **203 Link、ESP-NOW**（`net/link.h`、`net/now.h`） | 板子之间直接通信、同步演奏，不需要路由器 | 单独用约 354 KB 闪存、20 KB 内部内存；已经有 Wi-Fi 时只加 15 KB 和 0.7 KB；启动后再用 22 KB 内部内存 |
| **麦克风**（`mic/mic.h`） | 录音 | 没有测过；它和喇叭共用一个引脚，录音时喇叭不出声 |
| **输出电平**（`audio/level.h`、`audio/limiter.h`） | 该播多响、电平表、限幅器 | 只有头文件。会发声的固件都应该读 [LEVELS.zh-CN.md](LEVELS.zh-CN.md) |
| **卡上的文件**（`storage/files.h`、`settings_file.h`、`save_slots.h`） | 断电也不坏的文件、设置、存档 | 没有测过；在后台写入时有一个 5 KB 的任务 |

## 一直都在

`CardenzaHAL::Init()` 在每个固件里都会启动它们，没有选项；其中大部分是 ESP-IDF 的驱动。它们加上芯片自己的系统，就是一个固件最基本的样子。

| 部分 | 闪存 | 内部内存 |
| --- | --- | --- |
| 屏幕（`display`），含 SPI 和屏幕驱动 | 26 | 8.4 |
| SD 卡（`storage`），含 FAT 和卡的驱动 | 44 | 0.5 |
| 键盘和键灯（`keyboard`） | 8 | 0.4，一个 3 KB 的任务 |
| 声音输出和音量（`audio`），含 I2S 驱动 | 11 | 0.4 |
| 红外发射（`ir`），含驱动 | 9 | 2.4 |
| 板子的设置和芯片身份（`system`、`chip`），含 I2C 驱动 | 18 | 1 |

固件也可以不调用 `Init()`、只启动个别模块，但那样就没有菜单、没有截图、USB 不会自己启动，崩溃后也回不到启动器。不要为了省空间这样做。

## 怎么选

| 您的固件 | 这样做 |
| --- | --- |
| 新做的 | 用默认设置 |
| 实时发声、模拟器，或内部内存紧张 | 关掉社区在线，再把 HOME 的任务放进 PSRAM。CardenzaSynth 两个都做了 |
| 用 HAL 的 `net/net.h` 上网 | 社区在线可以留着：Wi-Fi 反正已经在固件里，两者共用一个连接 |
| 用自己的 ESP-IDF 代码管 Wi-Fi | 关掉社区在线：无线不能有两个主人 |
| 完全没有声音 | 关掉 USB 音频 |
| 播放采样 | 去掉不提供的格式 |
| 固件太大，板子放不下 | 先关社区在线，再去掉采样格式，再用 `CONFIG_COMPILER_OPTIMIZATION_SIZE=y` |

改完看看效果：固件大小用 `idf.py size` 和 `idf.py size-components`，固件在板子上运行时用 `203cli board memory`。

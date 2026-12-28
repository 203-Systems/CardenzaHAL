# 为 Cardenza 开发固件

[English](developing.md)

这块板子上的 ESP32-S3 有哪些容易忽略的地方。这些都是在 CardenzaSynth 里踩过的坑，下面每个数字都是在板上实测的。HAL 的 README 讲它的接口；这里讲芯片和它周围的工具链。

## 内存

- **两种内存。** 内部 RAM（约 300 KB 堆）快，而且是 SD 卡的 DMA、中断和写闪存期间运行的代码唯一能用的内存。PSRAM（2 MB，四线，和闪存共用总线）慢：适合每一步、每一屏或按需读取的数据（Pattern、快照、采样、列表），不适合每个音频采样都要碰、中断或 DMA 要用的东西。SD 卡读进 PSRAM 时，驱动会退化成一次一个扇区。
- **别让 malloc 自己用 PSRAM**，除非你就是要这样：[`examples/psram_heap`](../examples/psram_heap) 把 PSRAM 映射好，以单独的能力加进堆，驱动和 C 库都留在内部 RAM，你的代码在需要的地方明确申请 PSRAM。
- **用 `MALLOC_CAP_INTERNAL` 量内部 RAM**：`heap_caps_get_free_size(MALLOC_CAP_8BIT)` 把 PSRAM 也算进去了。
- **任务的栈也占内部 RAM**，往往是固件里最大的几块。大部分时间在等的任务，栈可以放进 PSRAM：`System::StartTaskInPsram`（[`system/psram_task.h`](../system/psram_task.h)，要开 `CONFIG_SPIRAM_ALLOW_STACK_EXTERNAL_MEMORY=y`）。这样的任务自己不能碰闪存（NVS、分区：ESP-IDF 会断言停机），也不能自己进深度睡眠；非做不可的那一小段用 `System::OnInternalStack`。
- **`new` 失败会让板子重启。** ESP-IDF 默认不带异常编译，libstdc++ 的 `new (std::nothrow)` 内部调用普通 new，所以也会中止。把它们替换掉（示例里有）：nothrow new 返回空指针，内部 RAM 满了两者都转到 PSRAM。大块内存一律用 nothrow new，失败时在屏幕上说出来。用的时候才申请，不用就归还；不要大的静态缓冲；音频的每一块里不申请内存。
- **开了 PSRAM 后的原子操作。** ESP-IDF 会给所有代码加上 `-mdisable-hardware-atomics`：原子操作变成库函数调用，而 `std::atomic_flag::test_and_set` 变成普通的读和写，根本不是原子的（拿它做的自旋锁让板子卡死过）。改用 `std::atomic<bool>::exchange`。64 位原子操作是库函数，背后是两个核共用、关中断的一把锁：实时任务用的原子量保持 32 位。

## 热路径代码

- **`std::memcpy` 是一次 ROM 调用**，哪怕只拷一个字（ESP-IDF 用 `-fno-builtin-memcpy` 和 `-memset` 编译）。循环里用 `__builtin_memcpy`，配合 `__builtin_assume_aligned` 就是一条读指令（240 x 135 一帧的哈希从 3.6 ms 降到 0.4 ms）。
- **FPU 没有除法**：一次浮点除法是约 80 个周期的 ROM 调用。先算一次倒数再乘；每个采样里不做除法。
- **每个采样、每个声部调用一次函数，比声音本身还贵。** 按块渲染。
- **闪存里的代码经过 32 KB 指令缓存运行**（`CONFIG_ESP32S3_INSTRUCTION_CACHE_32KB`），两个核共用。最热的代码用链接脚本片段（`.lf`）放进 IRAM，只放代码，只放每个采样都要跑的。满是 `1.0` 字面量的 C 代码要加 `-fsingle-precision-constant`，否则每个都是软件双精度。
- **闪存用 QIO、120 MHz**（[`board/sdkconfig.defaults`](../board/sdkconfig.defaults)）：DIO 下闪存里的代码要多花约 40%。

## 写闪存

写内部闪存期间，两个核的缓存都会停（一次 NVS 写约 45 ms）：闪存里的代码和不在 IRAM 的中断都跟着停（按键灯扫描停在某一行上，那一行就亮了）。数据放 SD 卡。如果一定要用 NVS，用自己的命名空间，绝不擦除整个分区：那里存着 203 Launcher 的已装软件登记。

读取 Launcher 保存的 Wi-Fi 网络和社区账号不需要写权限：[`Net::ReadLauncherSettings`](../net/net.h) 通过只读的分区表项打开分区，从不修复它。Wi-Fi 不加限制时会写 NVS：Net 用 RAM 存储启动它，用 Wi-Fi 的固件要设置 `CONFIG_ESP_PHY_CALIBRATION_AND_DATA_STORAGE=n`（否则 PHY 会把校准数据存进 NVS）。详见 README 的“网络”一节。

## SD 卡上的文件

- **固件的文件夹是 `/sdcard/Apps/<AppName>/`**（[`storage/app_dir.h`](../storage/app_dir.h)，[SD-CARD.zh-CN.md](SD-CARD.zh-CN.md)）：卡的根目录下不放东西，`/sdcard/Launcher/`（203 Launcher 的）里也不放。把文件夹搬过去的固件在启动时调用一次 `Storage::MigrateAppDir`：只改一次名，不复制（FAT 在同一张卡上改名，不管文件夹里有多少东西都只要几毫秒）。
- **不要通过没有缓冲的 `FILE` 读**：newlib 会一个字节一个字节地读（一个 2 KB 的块花了 33 ms，还占住一个核）。对文件描述符用 `read()`，或者给 `FILE` 设缓冲。
- **通过 [`storage/files.h`](../storage/files.h) 写文件**（整个替换一个文件、往日志后面追加、改名、删除；
  [SD-CARD.zh-CN.md](SD-CARD.zh-CN.md)）：用户随时可能拔电，那里每一步都检查过。设置：
  [`storage/settings_file.h`](../storage/settings_file.h)；游戏存档：[`storage/save_slots.h`](../storage/save_slots.h)。
- 只有打开 FAT 的打开文件锁（`CONFIG_FATFS_FS_LOCK`，2026-12 起板子的默认配置 `board/sdkconfig.defaults` 里是 12）
  时，FAT 才拒绝改名或删除打开着的文件；ESP-IDF 默认是 0，这时改名、删除照样进行，还会释放读的一方仍在用的簇。
  `SDKCONFIG_DEFAULTS` 里要把板子的默认配置放在最前面。FAT 不分大小写（`Song` 和 `SONG` 是同一个文件）。
- 读一次卡约 2 ms，不管读多少：按几 KB 的块读，放在比界面低的任务里读，绝不在音频任务里读。
- **音频采样**（WAV、AIFF、FLAC、MP3、Ogg Vorbis）：[`sample/sample.h`](../sample/sample.h)，[SAMPLES.zh-CN.md](SAMPLES.zh-CN.md)。它按这里说的方式读卡，读进你指定的内存。它的 FLAC 和 Vorbis 解码器要用调用者任务最多 8 KB 栈：给这个任务 12 KB。

## 屏幕与时钟节拍

- **用 `Display::PresentChanged` 配 `Display::FramePacer` 循环提交画面**（[DISPLAY.zh-CN.md](DISPLAY.zh-CN.md)）：只发变了的，按屏幕的扫描顺序，80 MHz（还没在板子上测过：HAL 的模型 `tests/display_bench.cpp` 算出画面不动时每帧约 0.5 ms，整屏约 8 ms；`Display::LastFrame()` 可以测你自己的）。
- **被 `esp_lcd` 或 SPI 回调唤醒的任务要等到下一个 tick 才运行**，除非回调里自己请求切换（`portYIELD_FROM_ISR`）：ESP-IDF 的 SPI 屏幕 IO 不看回调的返回值。HAL 的屏幕在 2026-11-23 以前就是这样等每条 8 行的带子：1000 Hz 时整屏 17 ms，ESP-IDF 默认的 100 Hz 时 170 ms。你自己的驱动如果在这种回调上等待，也有同样的问题。
- **这块屏没有撕裂效应信号**：扫描时写进去的内容，可能在一次刷新里一半旧一半新。每帧小步移动、换页在一帧内完成，就看不出来；详见 [DISPLAY.zh-CN.md](DISPLAY.zh-CN.md)。

## USB

`CardenzaHAL::Init` 会启动 USB（`CONFIG_CARDENZA_HAL_USB_AUTOSTART`），从 USB-Serial-JTAG 接过 PHY：固件就没有 USB-Serial-JTAG 串口了，只有它选的类（默认 MIDI、音频、HID、WebUSB；打开后还有 CDC 串口，它也认 esptool 的复位）。用 `203cli log`（或 [`tools/cardenza_usb.py`](../tools/cardenza_usb.py) 的 `console`）读它的控制台，用 `203cli flash` 刷，或者先 `command download`（ROM 下载模式）、`command launcher` 再刷。ESP32-S3 除 EP0 外有四个 IN 端点，默认的类全占了：你要的类放不下时，编译会停下并说明该关哪个（[README](../README.zh-CN.md#usb-设备用法)）。要在 USB-Serial-JTAG 上用 JTAG 调试，关掉 `CONFIG_CARDENZA_HAL_USB_AUTOSTART`，也不要调用 `USB::Init`。

## 卡死或崩溃时

- 调试版本加上 [`board/sdkconfig.debug`](../board/sdkconfig.debug)：任务卡住时板子会带着调用栈重启。
- 每次开机先打印版本号、Git 提交和 ELF 的哈希（`esp_app_get_elf_sha256`，见 [`cmake/firmware_info.cmake`](../cmake/firmware_info.cmake)），并保存给过别人的每个版本的 ELF：`xtensa-esp32s3-elf-addr2line -pfiaC -e <固件>.elf <地址>`。
- 把日志放在崩溃带不走的地方：RTC 慢速内存在 panic 和软件重启后还在（断电不行）。CardenzaSynth 的 `Devices/Cardenza/DeviceLog.cpp` 就保存这样一个环形缓冲，再复制到 SD 卡。

## 在 203 Launcher 下运行

Cardenza 平时运行 203 Launcher，由它安装和启动各个固件。被它启动的固件：

- 装在 Launcher 划出的分区里：从不改分区表、otadata 和 Launcher 自己的分区。在电脑上用 [`tools/uploader`](../tools/uploader/README.zh-CN.md) 把编好的固件交给 Launcher 安装（`serial_flasher.py`），再登记名称、UUID 和版本（`register_app.py`）。只有没装 Launcher 的板子才直接刷（即使那样，[`board/partitions.csv`](../board/partitions.csv) 也保留 Launcher 的区域，[`tools/cardenza_flash.py`](../tools/cardenza_flash.py) 拒绝抹掉 Launcher）；
- 数据放在 SD 卡上自己的文件夹 `/sdcard/Apps/<AppName>/` 里（Launcher 的在 `/sdcard/Launcher/`），不碰 Launcher 的 NVS 记录（见上）；可以通过 `net/net.h` 读取 Launcher 保存的 Wi-Fi 网络和社区账号；
- 运行在 Launcher 的 bootloader 下，闪存是 QIO：按 QIO 构建。固件看到的闪存大小（`esp_flash_get_size`）也由这个 bootloader 的镜像头决定：16 MB；用 0.3.3 及以前的 Launcher 刷的板子是 8 MB（直到用 USB 重新写它的 bootloader），虽然每台 Cardenza 都有 16 MB。按 16 MB 构建（[`board/sdkconfig.defaults`](../board/sdkconfig.defaults)），不要开 `CONFIG_SPI_FLASH_SIZE_OVERRIDE`，也不要碰自己分区以外的闪存；
- 在 app 描述里带上版本号：`PROJECT_VER`（`cardenza_read_version`）就是 Launcher 在它下面显示的版本。列表里的名字不是项目名，而是登记或安装时用的名字；直接刷进去的固件显示分区名；
- 用 [`System::RestartIntoLauncher()`](../system/launcher.h) 回到 Launcher（Launcher 的重启票据：即使打开了“Resume after reset”也进入 Launcher 首页，而普通的 `esp_restart()` 在这时会重新启动固件；从电脑上用 USB 的 `command launcher` 效果相同；用手：按一下 HOME 打开系统菜单选“返回启动器”，或开机、复位时按住 FN）；
- 运行时也在 203 社区在线：在线服务（[`net/presence.h`](../net/presence.h)，默认打开）让设备保持在线，把网站发来的固件（以及 Launcher 自己的升级）交给 Launcher。给它一个钩子先保存工作（或者拒绝）；告诉它你在做什么（`Presence::SetActivity`：出声时 `RealTime`，需要收回 Wi-Fi 的内存和时间时 `Quiet`）以及你要留多少内部内存（`SetRamFloor`）；固件要自己运行 Wi-Fi 之前把它关掉（`Presence::Enable(false)` 或 Kconfig）；
- 发布到 203 社区，和每个固件一样，包括 203 Systems 自己的：由 CI 用 [`.github/actions/community-publish`](../.github/actions/community-publish/action.yml) 和受信任发布发布（推送到 main 是 dev，等于版本号的 `vX.Y.Z` 标签是 stable，`vX.Y.Z-beta.N` 是 beta），第一个版本用 `203cli` 手动发布（[FIRMWARE-PROJECT.md](FIRMWARE-PROJECT.md#8-publish)：工程需要哪些文件、社区检查什么、版本与渠道）。旧的 Launcher hub（[`launcher-publish`](../.github/actions/launcher-publish/action.yml)）只在还有 Launcher 0.2.0 的过渡期里接收 203 官方正式版的镜像。

完整规则（登记、元数据、安装）见 Launcher 自己的文档。

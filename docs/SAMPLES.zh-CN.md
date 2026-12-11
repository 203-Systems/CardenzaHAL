# 从 SD 卡读取音频采样

[English](SAMPLES.md)

CardenzaHAL 把音频文件（卡上的，或内存里的）读进固件指定的内存：文件里是什么（`Probe`）、整段或其中一段读成
int16、float 或文件原样的采样（`Load`）、放不进内存的长文件随读随用（`Stream`）、任何文件转成卡上普通的 PCM16
WAV（`Transcode`）。用户 2026-12-06 的要求：“hal也要加入采样类的库,让固件很方便可以读取到sd卡采样和解析进入需要的内存池”，
“我希望它可以做到支持多种格式。尽可能做到完善”。

头文件（从 HAL 根目录包含）：

- [`sample/sample.h`](../sample/sample.h)：固件包含这个。按路径读卡上的文件，板子的内存（`BoardHeaps()`，ESP-IDF 的
  `heap_caps`）。
- [`sample/sample_reader.h`](../sample/sample_reader.h)：库本身，纯 C++（不依赖 ESP-IDF）：任何 `Source`（文件，或
  `MemorySource`：flash 或内存里的文件）、任何 `Heaps`、固件自己的 `Allocator`。主机测试和模拟器都能编译。
- [`sample/file_source.h`](../sample/file_source.h)：`FileSource` 和 `FileWriter`，通过 POSIX 文件描述符读写。

## 最短的用法

```cpp
#include "sample/sample.h"

namespace Sample = CardenzaHAL::Sample;

// 一个鼓点：整段读成单声道 int16，放进 PSRAM（PSRAM 总留 256 KB 不用）。
Sample::Sample kick;
Sample::LoadOptions options;
options.conversion = {Sample::Type::Int16, Sample::Channels::Mono};
if (Sample::Error error = Sample::Load("Samples/kick.flac", kick, options); error != Sample::Error::None)
    ESP_LOGW("app", "kick: %s", Sample::ErrorText(error));
// kick.Int16(), kick.Frames(), kick.SampleRate(), kick.FileInfo().loop, kick.FileInfo().rootNote

// 长的：边放边读。固件自己的任务（优先级低于音频）填一块缓存，音频线程只读缓存。
Sample::Stream stream;
Sample::StreamOptions streamOptions;
streamOptions.conversion = {Sample::Type::Int16, Sample::Channels::Stereo};
Sample::Open("Samples/pad.wav", stream, streamOptions);
int16_t block[1024 * 2];
uint32_t got = 0;
stream.Read(48000, block, 1024, got);   // 从第 48000 帧起 1024 个立体声帧
stream.ReadNext(block, 1024, got);      // 接着的 1024 帧
```

路径可以是绝对路径（`/sdcard/...`），也可以相对于固件在卡上的文件夹（`Storage::AppPath`：`Samples/kick.flac` 就是
`/sdcard/Apps/<AppName>/Samples/kick.flac`，见 docs/SD-CARD.zh-CN.md）。所有读取都在调用它的任务上进行。**不要在
音频线程或中断里调用**：读一次卡要几毫秒，打开一个 FLAC 或 Vorbis 文件要几十毫秒。
[`examples/sample_check`](../examples/sample_check) 对卡上一个文件夹里的每个文件把每一步都做一遍，并记录耗时。

## 格式

| 文件 | 编码 | 循环、根音、标记 |
| --- | --- | --- |
| WAV (RIFF) | PCM 8（无符号）、16、24、32 位及其间任意位数；float 32、64；A-law；mu-law；IMA ADPCM (DVI)；MS ADPCM；以上任何一种放在 `WAVE_FORMAT_EXTENSIBLE` 里 | `smpl`（正向、来回、反向循环；MIDI 根音和微调）、`inst`、`cue ` |
| RIFX | 同上，大端 | 同上 |
| RF64、BW64 | 同上，超过 4 GB 的文件（`ds64`） | 同上 |
| Wave64 (Sony) | 同上 | 同上 |
| AIFF | PCM 8 到 32 位（有符号，大端） | `INST`（持续循环、基准音、失谐）、`MARK` |
| AIFF-C | `NONE`、`twos`、`sowt`（小端）、`fl32`、`fl64`、`ulaw`、`alaw`、`ima4`（Apple IMA4） | 同上 |
| FLAC、Ogg FLAC | 4 到 32 位，最多 8 声道（dr_flac） | 注释 `LOOPSTART` 加 `LOOPLENGTH` 或 `LOOPEND` |
| MP3 | MPEG-1、2、2.5 的 Layer I、II、III（dr_mp3、minimp3）；跳过 ID3v2；有 LAME 标签时无缝 | 无 |
| Ogg Vorbis | 最多 32 声道（stb_vorbis） | 注释 `LOOPSTART` 加 `LOOPLENGTH` 或 `LOOPEND` |

不读：Opus、Speex 等其他 Ogg 流（`Unsupported`），AAC / M4A、WMA、ALAC 等（`NotAudio`）。最多 32 声道、768 kHz；
采样率保持原样（不重采样）。FLAC、MP3、Vorbis 都可以从构建里去掉（见下文）。

文件里有什么由 `Info` 给出：容器和编码、采样本身的格式（`Info::format`，即 `Type::Native` 得到的）、声道、采样率、
位数、帧数（MP3：有 LAME 标签时不含编码器的延迟和填充）、数据位置、第一个循环（`end` 是循环最后一帧的下一帧：
`smpl` 的包含式终点加一）和循环个数、根音和音分微调、前 8 个标记，以及寻址的代价（`Info::seeking`，见下文）。

## 采样转换成什么

`Conversion` 决定读文件时每一帧变成什么，一块一块地转（从不多复制一份）：

- `Type::Int16`、`Type::Float32`（-1 到 1）或 `Type::Native`（文件原样的采样，不损失：`Info::format`，内存里总是小端）。
- `Channels::Keep`、`Mono`（各声道的平均）、`Stereo`（单声道复制到两边；多声道取前两个）或 `Pick`（只取一个声道，
  `pick` 从 0 起）。

缩窄时四舍五入并钳位；float 钳在 -1..1，NaN 当静音。16 位到 16 位是直接复制。

## 内存

采样放在哪里由 `LoadOptions::pool` 决定：

| Pool | |
| --- | --- |
| `Any`（默认） | 有 PSRAM 时放 PSRAM，否则放内部 RAM。不会因为 PSRAM 满了就改用内部 RAM。 |
| `Psram`、`Internal` | 只用这一种。中断或写 flash 期间要读的数据放内部 RAM。 |
| `Allocator` | 固件自己的分配器（`Work::allocator`：arena、定长块池等）。 |
| `Buffer` | 固件自己的缓冲区（`buffer`、`bufferBytes`，4 字节对齐）：采样不再分配内存。 |

每一块内存在申请之前都先检查：剩余空间减去这一块不能低于底线（`psramFloor` 256 KB，`internalFloor` 24 KB），最大的
空闲块也必须放得下。放不下就返回 `Error::NoMemory`，不会崩溃，已经申请的都会还回去。`Sample` 析构时释放它的内存
（`Release()` 把内存交给调用者）。

库自己用的内存：

- **中转块**：SD 卡的 DMA 访问不到 PSRAM，所以文件按整扇区读进一块内部的、可 DMA 的 RAM（默认 4 KB，放不下时 1 KB；
  或者固件自己的 `Work::bounce`），再从那里复制到目的地。调用期间借用、结束归还；流在关闭前一直持有。`MemorySource`
  直接原地读，不需要中转块。
- **工作内存**（`Work::workPool`，默认 `Any`）：文件打开期间解码器占用的内存。以下是主机上对测试文件的测量（板子是
  32 位指针，会略少）：

| 编码 | 打开期间 | 打开的那一刻 |
| --- | --- | --- |
| PCM、float | 0.4 KB | |
| A-law、mu-law | 4.5 KB | |
| IMA、MS ADPCM | 6 KB | |
| Apple IMA4 | 1 KB，寻址过后再加 0.75 KB（立体声）用来记住可以从哪里开始解码 | |
| FLAC | 25 KB | |
| Ogg FLAC | 90 KB | 155 KB |
| MP3 | 53 KB（每个寻址点另加 24 字节） | |
| Ogg Vorbis | 110 到 170 KB（立体声，质量 4 到 9） | 最多再多一半 |

文件打开以后，每读一块都不再分配内存；除了 Kconfig 选项说明里列出的，没有静态内存。

## 流

`Stream` 用于放不进内存的长采样：`Read(frame, destination, frames, got)` 从任意位置转换读取，`ReadNext` 从上次读到的
地方接着读。流会一直打开着文件：HAL 挂载卡时最多同时打开 5 个文件（`storage/storage.cpp`），所以一个固件同时只能流
几个文件，不能几十个。流不给音频线程用：在固件自己的任务里提前读进缓存，音频线程只读缓存，这个任务的优先级要低于
音频。一个流只属于一个任务（内部没有锁）。

不是从下一帧接着读时的代价，`Info::seeking`：

| 编码 | `seeking` | 跳到别处读 |
| --- | --- | --- |
| PCM、float、A-law、mu-law | `Instant` | 读一次 |
| WAV 里的 IMA、MS ADPCM | `Instant` | 读一次，从所在块的开头解码 |
| Apple IMA4 | `Search` | 每个包接着上一个包：从流读的时候记住的最多 64 个位置里最近的一个开始解码 |
| FLAC、Ogg FLAC | `Search` | 用它的寻址表，没有就搜索它的帧 |
| Ogg Vorbis | `Search` | 搜索它的页 |
| MP3 | `FromStart`，或设了 `StreamOptions::mp3SeekPoints` 时 `Search` | 往回跳：从头重新解码；有寻址点（打开流时扫一遍帧头建立）：从最近的点开始 |

所有寻址都是精确的：要哪一帧就读到哪一帧。

## Transcode：压缩文件转成卡上的 PCM

`Transcode(from, to)` 把这个库能读的任何文件写成 16 位 PCM WAV：循环和根音写进 `smpl`（换算到写出的那一段），
声道按要求（要流式播放的文件用 `Mono` 或 `Stereo`），可以只写一段（`firstFrame`、`frameCount`），每写一块调用一次
`progress`（返回 false 就停下：`Error::Cancelled`）。它通过文件库的 `AtomicWriter` 写（[SD-CARD.zh-CN.md](SD-CARD.zh-CN.md)）：先写
`<to>.tmp`，同步后放到位，所以 `to` 原有的文件只有在新文件完整之后才被替换，任何时刻断电都留下旧文件或新文件之一；失败
或取消时删掉 `.tmp`。`from` 可以就是 `to`。文件头 512 字节，采样从一个扇区的开头开始。要流式播放压缩采样的固件：转一次，然后流这个 WAV（`Instant` 寻址，
不占解码器内存）。

## 栈

解码器跑在调用者任务的栈上，有的要用很多。打开或解码文件之前，库会把任务剩下的栈（`Heaps::StackLeft()`：板子上是
栈指针到任务栈底的距离）和这种格式需要的比较，不够就返回 `Error::StackTooSmall`，而不是把栈用爆：

| 步骤 | 需要（-O2、-Os、-Og） | 不优化（-O0） |
| --- | --- | --- |
| 打开 WAV、AIFF | 3 KB | 4.5 KB |
| 打开 MP3 | 5 KB | 6.5 KB |
| 打开 Ogg Vorbis | 7.5 KB | 9 KB |
| 打开 FLAC | 8 KB | 21 KB |
| 读 PCM（以及 Transcode 的写入） | 2.5 KB | 4 KB |
| 读 ADPCM、FLAC | 3.5 KB | 5 KB、18 KB |
| 读 MP3 | 4 KB | 6 KB |
| 读 Ogg Vorbis | 6 KB | 8.5 KB |

这些都是调用点以下需要的，所以一个要读任何格式的任务需要大约 9 KB 栈再加上它自己用的（`examples/sample_check` 用
12 KB）。`app_main` 的 3.5 KB（ESP-IDF 默认）除了 PCM 都不够。数字来自编译器（ESP-IDF 5.3.5 的 xtensa GCC 13.2，
`-fstack-usage -fcallgraph-info`：每个解码器最深的调用路径，取 -O2、-Os、-Og 中最大的），再加 2 KB 给读回调、
它下面的 SD 卡驱动（约 1 KB）和一次中断的栈帧：见 `sample/internal/decoding.h`，解码器或 ESP-IDF 更新时要重新测量。
不是任务自己的栈（`esp_execute_shared_stack_function`）不检查。

## 错误

`Error` 和 `ErrorText(error)`（几个词，用于日志或屏幕）：

| 错误 | | 怎么办 |
| --- | --- | --- |
| `NoCard` | 路径在卡上，但没有挂载卡，或卡正借给电脑 | |
| `OpenFailed` | 文件不存在或打不开（Transcode：建不了） | |
| `ReadFailed`、`WriteFailed` | 卡出错（WriteFailed：满了？） | 关闭打开的文件，然后在固件自己的任务里调用 `Storage::CheckAfterIoError()` |
| `NotAudio`、`Unsupported` | 不是这个库能读的格式；认识但不解码（Opus、去掉了的解码器） | `HasDecoder(codec)` 说明哪些在 |
| `Truncated`、`BadHeader`、`BadFormat`、`NoData`、`Corrupt` | 文件损坏或是空的 | |
| `NoMemory`、`BufferTooSmall`、`TooLong` | 底线以上没有空间；固件的缓冲区太小；超过 2^32 帧或 2 GB | 读一段（`firstFrame`、`frameCount`）、改用流，或者要得少一点（`Mono`、`Int16`） |
| `StackTooSmall` | 任务的栈（见上） | 换一个栈更大的任务调用 |
| `BadArgument`、`Cancelled` | 文件没有的声道、超出文件的范围、未对齐的缓冲区；Transcode 的进度回调要求停下 | |

有损文件（MP3、Vorbis）读出能解码的部分，最多 `Info::frames`；其他格式读出它声明的全部帧，否则返回 `Truncated`。

## 构建选项和代价

menuconfig：CardenzaHAL > Samples，每个解码器默认打开。不调用这个库的固件不会链接它的任何部分；调用了的固件
（ESP-IDF 5.3.5，ESP32-S3）：

| 部分 | -O2（Performance）的 flash | -Og（Debug，默认）的 flash | 静态 RAM |
| --- | --- | --- | --- |
| 库本身、WAV / AIFF 及其编码 | 28 KB | 26 KB | 12 字节 |
| `CARDENZA_HAL_SAMPLE_FLAC` | 61 KB | 77 KB | 80 字节 |
| `CARDENZA_HAL_SAMPLE_MP3` | 29 KB | 27 KB | |
| `CARDENZA_HAL_SAMPLE_VORBIS`（含它用到的 C 库部分） | 38 KB | 35 KB | 1 KB 内部 RAM（stb_vorbis 的 CRC 表） |

去掉的解码器对应的文件返回 `Unsupported`；`HasDecoder()` 说明哪些在。

## 解码器

FLAC、MP3、Vorbis 由单文件库解码，放在 [`sample/third_party`](../sample/third_party)，和作者发布的完全一样（版本和
许可见那里的 README）：David Reid 的 dr_flac 和 dr_mp3（dr_mp3 内含 Lion 的 minimp3）、Sean Barrett 的
stb_vorbis，都是公有领域，另可选 MIT 类许可（MIT-0、MIT；minimp3 是 CC0）；许可全文在 `licenses/`。它们通过库的
回调经中转块读文件（stb_vorbis 通过库自己的 `FILE`，`fopencookie`），从工作内存分配，配置在
`sample/internal/config.h`：dr_mp3 预读 16 KB 而不是 64 KB，stb_vorbis 的哈夫曼快表每个码本 256 项而不是 1024 项
（每个文件少 48 KB，在主机上还更快）。ESP-IDF 编译 stb_vorbis 时加 `-fno-expensive-optimizations`：-O2 下它的
GCC 13.2 在 stb_vorbis 的 `decode_residue` 里出现编译器内部错误。

用测试文件和 FFmpeg 7.0 对比：MS ADPCM、Apple IMA4、A-law、mu-law 逐位一致；IMA ADPCM 与 IMA 参考解码器逐位一致
（和 libsndfile 一样；FFmpeg 用乘法，差几个最低位）；FLAC 与原始信号逐位一致；MP3（Layer II、III）和 Vorbis 在编码本身
的误差之内（32 到 128 kbit/s 时信噪比 22 到 34 dB）。

## 测试

- [`tests/sample_test.cpp`](../tests/sample_test.cpp)（CTest `CardenzaSampleTests`，GCC 和 Clang 下开 AddressSanitizer
  和 UBSan）：每种格式和编码对照参考 PCM，1、2、3、8 声道的每种转换，逐个 chunk 构造的文件（循环、标记、少见的
  chunk 顺序、RIFX、extensible），用让每次分配轮流失败的假内存测试各种内存池和底线，中转块的读取，在随机位置读流并和
  整段读取对比，Transcode，读到一半出错的卡，栈检查，以及损坏的文件（在文件中逐步截断、随机翻转位）。
  `CardenzaSampleNoDecoderTests` 是去掉三个解码器的构建。
- [`tests/sample_fixtures`](../tests/sample_fixtures)：测试文件，由 `make_fixtures.py`（Python 和 FFmpeg，每个字节
  都可复现）从它自己写出的信号生成。
- [`examples/sample_check`](../examples/sample_check)：在板子上或浏览器里，把卡上一个文件夹里的每个文件探测、读入、
  流式读取，并转换其中一个。CI 启动它的网页版本，卡上放着测试文件（`tests/web/boot_test.mjs --put`）。

还没有在板子上测量：每种格式从真实 SD 卡读入和寻址要多久。`examples/sample_check` 会把它记录下来。

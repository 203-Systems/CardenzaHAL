# SD 卡的目录结构

[English](SD-CARD.md)

鸣片上的每个固件都和 203 Launcher、和别的固件共用一张 SD 卡（用户 2026-11-23 的决定）。卡的根目录下不放
任何文件：Launcher 一个文件夹，每个固件各一个文件夹，用户的截图一个文件夹（用户 2026-11-24）。

```
/sdcard/                      卡（FAT，由 CardenzaHAL::Init 挂载：storage/storage.h）
  Launcher/                   203 Launcher 的：它下载的固件、它的设置文件、备份、字库
  Apps/
    <AppName>/                一个固件的（storage/app_dir.h：Storage::AppDir()）
      Settings/               它的设置文件：app.cfg（Storage::AppSettings()），更多的用 <名字>.cfg
      Saves/                  用户自己选择保存、读取的：游戏存档、工程、文档
      Data/                   固件自己的工作数据（数据库、测量序列、索引）
      Session/                下次启动时恢复的工作状态（自动保存）：丢了也不要紧
      Cache/                  可以重新生成的：固件或用户随时可以删
      Logs/                   log.txt（还有 log.1.txt，上一份）
      Exports/                给电脑用的文件（CSV、WAV、PNG、TXT），固件不再读回
      <类别>/                 用户只给这个固件放的东西，启动时建好，方便用户找到
                              （Cardenza Synth：SoundFonts/、Voices/）
    CardenzaSynth/            比如 Cardenza Synth 的
  screenshot/                 用户的截图，来自所有固件和 Launcher（HOME + 空格）
    2026-11-24_153012_CardenzaSynth.png
    shot-0001_Launcher.png    （截图时板子的时钟还没设好）
    .upload-queue             还要传到社区账号的（一个日志）
```

## 固件要遵守的

- **所有文件都放在自己的文件夹** `/sdcard/Apps/<AppName>/` 里：`Storage::AppDir()`、`Storage::AppPath("Settings/app.cfg")`。
  往一个文件夹里写之前先用 `Storage::EnsureAppDir("Settings")` 建好它（`/sdcard/Apps/<AppName>` 也一起建）。
  不往卡的根目录、`/sdcard/Launcher/` 或别的固件的文件夹里写；用户自己选了别的固件的文件（一个采样、一个工程）
  时可以读，不能写。
- **`Settings/` 和 `Logs/`**：用户（以及 `203cli board files` 这类工具）在这里找固件的设置和日志。上面其余的子文件夹
  是建议：这几类文件就用这些名字；固件自己特有的文件随意命名（Cardenza Synth 用 `Projects/` 和 `Presets/`）。
- **自己的文件夹以外什么都不放**：卡的根目录下只有 Launcher 的文件夹、`Apps/` 和 `screenshot/`，没有用户的决定不加新
  东西。所有固件都能读的媒体文件夹（采样、音乐）还没有定：定下来之前，一切都放在自己的文件夹里。
- **板子的设置不是文件**：音量、屏幕亮度、按键灯和语言由 HAL 存在 Flash 里，每个固件都一样
  （`system/settings.h`，[SETTINGS.md](SETTINGS.md)）。不要在卡上另存一份。
- **文件夹的名字**（`Storage::AppName()`）：设置了 `CONFIG_CARDENZA_HAL_APP_NAME`（menuconfig：CardenzaHAL）就用它，
  否则用应用描述里的工程名（CMake 的 `project()`，`203cli new` 会设好），再改成安全的 FAT 文件夹名：ASCII 字母、
  数字、`-`、`_` 和 `.`，其他字符变成 `_`（连着的几个变成一个），两端不留 `.`、`_`、`-`，最多 31 个字符，Windows
  保留的名字（`CON`、`NUL`、`COM1`……）后面加一个 `_`；什么都不剩时是 `App`。名字定下就别再改：以后改名就要把
  用户的文件搬过去（见下）。
- **没有卡是正常的**：照常运行（`Storage::IsMounted()` 为 false）；不要等卡、不要格式化、也不要因此重启。
- **用户随时可能拔电**：通过 HAL 的文件库 `storage/files.h`（见下）写文件，它绝不会留下写了一半的文件。

模板（`examples/template`，`203cli new` 复制的就是它）全都照做了：它在 `Settings/app.cfg` 里数自己启动了几次
（`Storage::AppSettings()`），每次启动往 `Logs/log.txt` 写一行（`Files::Appender`、`Files::Rotate`）。

## 名字

- **文件夹**：HAL 和文件库建的文件夹用 ASCII、首字母大写（`Settings`、`Saves`），`[A-Za-z0-9._-]`，最多 31 个字符
  （同上面文件夹名字的规则）。只有 `screenshot/` 是小写（用户的决定）。
- **固件生成的文件**：可打印 ASCII，不含 `\ / : * ? " < > |`，两端不能是空格或 `.`（所以不以 `.` 开头），不是
  Windows 保留的名字（第一个 `.` 之前是 `CON`、`NUL`、`COM1`……），最多 64 个字符，整个路径少于 200 个字符，扩展名
  小写。`Files::IsValidName` 检查一个名字。
- **文件库自己的名字**：`<f>.tmp`（没写完的，从来不读）、`<f>.bak`（上一个版本，只有 `<f>` 不在时才读）、
  `<f>.lost1` …… `.lost9`（被打断的改名可能留在某个文件的簇上的名字，留着等磁盘检查）以及以 `.` 开头的名字。自己的
  文件不要这样命名；`Files::List` 不列出它们，除非要求列出。
- **大小写**：FAT 不分（`Song.txt` 和 `SONG.TXT` 是同一个文件）。建文件之前不分大小写地比较名字，不建只差大小写的
  两个名字，显示时用用户自己的写法。
- **用户在电脑上起的名字**可能不合这些规则，照样能读：列出卡给出的名字（`Files::List`）。含有 FAT 代码页显示不了的
  字符的名字会带着 `?` 返回（`Entry::unreadableName`）：照样显示，并请用户在电脑上改名，因为用这个名字打不开它。
- **编号的一系列文件**（录音、截图、存档位）：`<前缀>-0001.<扩展名>`，编号补零，这样卡上的顺序和电脑上的一致。按编号
  排序，不按文件的时间。

## 写文件的规则

文件库（`storage/files.h`、`storage/settings_file.h`、`storage/save_slots.h`）遵守这些规则；绕过它的代码自己遵守。

1. **整个替换文件，绝不在原地改写**（`Files::WriteAtomic`；分几次写出的文件用 `Files::AtomicWriter`）：新内容先写到
   `<f>.tmp`，同步并关闭；删掉残留的 `<f>.bak`；`<f>` 改名成 `<f>.bak`；`<f>.tmp` 改名成 `<f>`；删掉 `<f>.bak`
   （`WriteOptions::keepPrevious` 时保留）。读的一方（`Files::ReadAtomic`、`Files::OpenForReading`）读 `<f>`，没有就读
   `<f>.bak`，从不读 `<f>.tmp`：任何一步断电，两者之一总是完整的。这就是 Cardenza Synth 的方案和名字，一个字节都不差。
2. **追加**日志、录音、数据序列（`Files::Appender`）：从内部内存按 2 KB 的块写出，写的期间至少每秒同步一次；读的一方
   要容忍最后一条记录不完整（以 `\n` 结尾的行，或者带长度和校验的记录）。`Files::Rotate` 在 `log.txt` 超过 64 KB
   （或你定的大小）时把它变成 `log.1.txt`。
3. **每一步都检查**：每个调用都返回 `Error`（`Describe` 给出 `CARD FULL`、`NO SD CARD`……，可以显示在屏幕上）。不要在
   紧凑的循环里重试：设置的延迟写入在失败 5 秒后才再试。
4. **不读 `.tmp`**：它可能在任何地方被截断。（2026-12 之前的模板先删掉 `<f>` 再把 `<f>.tmp` 改名，在这两步之间断电
   会只剩一个完整的 `<f>.tmp`，旧模板会读它；文件库把这种文件当作不存在。只在这种情况下读宽容的文本格式里单独剩下的
   `.tmp`，还没有做。）
5. **一个文件的簇绝不释放两次。** FAT 改名时先写新名字、再清旧名字：在这两步之间断电，两个名字指向同样的簇，删掉其中
   一个就释放了另一个还在用的簇。文件库删除残留的 `<f>.tmp` 或 `<f>.bak` 之前，先检查这个名字是不是和文件共用簇（卡上：
   大小和时间相同；电脑上：inode 相同）；可能共用时就把它改名成 `<f>.lost1`，文件库从不删它，日志提示做一次磁盘检查
   （`CardenzaStorage: ... kept as data.txt.lost1, not removed; check the card on a computer`）。没有残留的名字时这
   一步不花任何东西。（通过 FatFs 比较两个名字的起始簇才是准确的检查；HAL 还没有做。）
6. **不改名、不删除别人打开着的文件。** 板子的默认配置打开了 FAT 的打开文件锁（`CONFIG_FATFS_FS_LOCK=12`），FAT 会拒绝
   （`Busy`），而不是释放读的一方还在用的簇。两次读之间文件并没有打开：用 `Files::FileGuard` 占住它（按块播放的采样、
   正在给用户看的文件），文件库对它的写入、改名和删除都会得到 `Busy`。
7. **少开文件**：整个固件只有 5 个，HAL 的截图、`203cli board files` 和采样库都算在内。打开、做完、关上。
   `AtomicWriter` 或 `Appender` 打开期间占着一个文件；其他调用最多打开一个，返回前关上，遍历文件夹时一次只开一个
   （`Files::HoldsFile`）。
8. **不在音频任务或中断里碰卡**，界面任务里只做小文件（设置、一个存档）。卡的任务（`storage/io_queue.h`：`Io::Post`、
   `Io::Run`）比界面低；设置就在那里写。
9. **没有卡是正常的**（`NoCard`）：不要等卡、不要格式化、也不要因此重启。
10. **大文件先看空间**：给出 `WriteOptions::reserveBytes`（录音、导出），已知卡上的空间少于它加上余量（1 MB 或卡的
    1%，取大的）时，在写任何东西之前就返回 `Full`。`Storage::FreeBytes()` 是剩余空间，在卡的任务里统计，文件库每次
    写入后更新。写到一半卡满了是 `Full`：追加的已写内容保留（`Appender`），替换的文件保持原样。
11. **失败后文件库会问卡**（`Storage::CheckAfterIoError`）：还能应答的卡保持挂载（`Io`、`Full`），不应答的卡被停用
    （`CardLost`；`Storage::IsMounted()` 为 false，直到 `Storage::Init()` 再挂上一张）。`Files::LastFailure()` 是最近
    一次失败，可以放在状态栏。
12. **每个文件夹少于约 1000 项**：FAT 一个一个地查名字，长名字还要占好几项。很长的序列分到几个文件夹里
    （`Data/2026-12/`）。`Files::List` 默认只给前 256 项。
13. **一个文件只有一个写的一方**：文件库在写、改名或删除一个文件（或者 `FileGuard` 占着它）时，对这个名字的其他调用
    马上得到 `Busy`，不等待。卡借给电脑期间每个调用都是 `Lent`，什么都不碰。

```cpp
namespace Files = CardenzaHAL::Storage::Files;
using CardenzaHAL::Storage::Error;

Files::MakeFolders("Data");
Error e = Files::WriteAtomic("Data/scores.txt", text);        // 在 /sdcard/Apps/<AppName>/ 里
std::string back;
e = Files::ReadAtomic("Data/scores.txt", back, 16 * 1024);    // NotFound、TooLarge、NoCard……

Files::WriteOptions options;
options.reserveBytes = 2 * 1024 * 1024;                        // 现在就 Full，而不是写到一半
Files::AtomicWriter out;                                       // 分几次写出的文件
if (out.Begin("Exports/run.csv", options) == Error::None) {
    out.Write(header.data(), header.size());
    // ……一行行写……
    e = out.Commit();                                          // Commit 之前销毁：什么都没变
}
```

## 设置

`storage/settings_file.h`：`key=value` 行的文本文件，宽容地读，放在内存里；改动在最后一次改动一秒后、在卡的任务里
写出，所以按一个键改设置不花时间，断电最多丢这一秒。

```cpp
auto& settings = CardenzaHAL::Storage::AppSettings();          // 自己文件夹里的 Settings/app.cfg
int starts = settings.GetInt("starts", 0) + 1;
settings.SetInt("starts", starts);
```

- 格式就是 Cardenza Synth 的：`#` 注释行，键是 `a-z 0-9 _ .`，最多 48 个字符，值是可打印 ASCII，最多 200 个字符；
  最多 256 个键、16 KB。不认识的键保留，原样写回。
- 文件也是用户的（电脑、另一台设备）：写的时候重新读卡上的文件，只把这台设备的改动放上去，别处改的键保留；读不了就
  什么都不写，改动留着等。超过 16 KB 的文件既不读也不替换（改动留在内存里；日志说一次）。
- 更多的设置文件：`SettingsFile game("Settings/game.cfg")`，再 `Storage::Register(game)`，就会在一秒后写出。
- 板子离开之前（关机、重启、回到 Launcher：`SystemMenu::SetLeaveHook`）调用 `Storage::FlushAll()`。卡回来时（借给电脑
  又还回来）调用 `Storage::RefreshAllFromCard()`：用户可能改过文件。
- 没有卡时读到的是默认值，改动留在内存里等。

## 存档位

`storage/save_slots.h`，给游戏和工具用：编号的存档位，每个两份（`Saves/slot-1.a.sav`、`slot-1.b.sav`）。保存时
原地覆盖较旧的一份，所以保存中断电只坏正在写的那一份；读取时取校验通过的最新一份（64 字节的头：序号、数据的大小和
CRC-32、标题，以及头自己的 CRC-32）。不改名：一个存档位的文件名永远不变。

```cpp
CardenzaHAL::Storage::SaveSlots saves("slot", 3, kSaveFormat);   // kSaveFormat：你的数据的版本
saves.Save(0, &game, sizeof(game), "LEVEL 4");
uint32_t size = 0, format = 0;
if (saves.Load(0, &game, sizeof(game), &size, &format) == Error::None && format == kSaveFormat) { /* ... */ }
```

`List` 只读各存档位的头（标题、大小、序号），给存档列表用；`Erase` 删掉两份，先删较旧的。没有一份通过校验的存档位是
`BadData`；放不进缓冲区的是 `TooLarge`（绝不拿较旧的存档代替）。

## 卡的插拔

HAL 现在做的：

- **没有插卡检测。** `CardenzaHAL::Init` 挂载一次卡（`Storage::Init`）；`Storage::IsMounted()` 说明有没有挂上。没有
  卡时文件库对卡上路径的每个调用都是 `NoCard`，什么都不碰。
- **卡不再应答**是在某个操作失败时发现的：文件库调用 `Storage::CheckAfterIoError()`，把卡停用（`CardLost`）。固件
  想再挂载时（一个菜单项、下次启动）调用 `Storage::Init()`；HAL 从不自己去探测卡。
- **借给电脑**（`USB::Drive::Share`，见下）：每个调用都是 `Lent`，剩余空间未知；卡回来后固件调用
  `Storage::RefreshAllFromCard()`。
- **没有卡时的设置**留在内存里，卡能应答后再写出（每 5 秒试一次，没有挂载时不碰卡）。

开机时没有卡的这次运行是否一直当作没有卡（Cardenza Synth 的规则）、需要时探测卡、以及卡挂上、丢失、借出、还回的事件，
HAL 里还没有。

## 搬走旧文件

以前把文件放在别处的固件（卡根目录下自己的文件夹，比如 Cardenza Synth 到 2026-11 为止用的 `/sdcard/CardenzaSynth/`），
在启动时、读任何文件之前搬一次：

```cpp
CardenzaHAL::Init();
CardenzaHAL::Storage::MigrateAppDir("/sdcard/MyFirmware");  // 然后再从 AppDir() 读 Settings/...
```

它做的事（`storage/app_dir_logic.h`，在每一步之前都会断电的假卡上测试过）：

| 卡上 | 结果 |
| --- | --- |
| 没有旧文件夹 | 什么都不做（一次 `stat`）：只要还可能有旧卡，就一直留着这个调用 |
| 只有旧文件夹 | 改一次名，变成 `/sdcard/Apps/<AppName>`（先建 `/sdcard/Apps`）：不复制任何内容，不管里面有多少东西都只要几毫秒 |
| 两个文件夹都在 | 合并：新文件夹里没有的，改名移进去；两边都有的文件夹，照同样的办法合并；两边都有的文件留在旧文件夹，绝不覆盖、绝不删除；最后变空的文件夹删掉 |
| 新文件夹的位置上是一个文件，或者卡拒绝了某一步 | 停在那里（已经搬过去的就在新地方），下次启动再试 |

- **任何时刻断电都不丢东西。** 每一步都只是一次改名、建一个文件夹，或者删一个空文件夹，所以每个文件不在旧地方
  就在新地方；下次启动重新走同样的步骤，把它做完。（FAT 改名时先写新名字、再清旧名字：恰好在这两步之间断电，
  两个名字会指向同样的文件，下次启动不会动它们；电脑上的磁盘检查可以把它整理好。）
- 搬了或者留下了东西时**写一行日志**（标签 `CardenzaStorage`）：`moved /sdcard/MyFirmware to /sdcard/Apps/MyFirmware`，
  或者 `merged ...: 3 moved, 2 left in the old folder (already there: Settings/app.cfg, ...)`。留下的东西一直在旧文件夹里，
  直到用户删掉（或者新文件夹里不再有同名的，下次启动就移进去）。
- 它需要已经挂载的卡，并且要独占卡：在别的代码用文件之前调用。

### 退回旧版本

搬完以后，用户可能装回旧版本的固件。旧版本还是去它的旧文件夹找：发现文件夹没了（或者只剩合并时留下的），就像用
一张新卡那样启动（默认设置，看不到用户的文件），并为它要保存的东西重新建起旧文件夹。它不会碰 `/sdcard/Apps/` 里的
任何东西。用户再装回新版本时，合并会把旧版本存在那里、而新文件夹里没有的东西搬过去；两边都有的（比如它的设置文件，
或者它改写过的某个工作文件）留在旧文件夹：想要那一份就手动拷过去。搬家的那个版本，在发布说明里写清楚这一点。

## 截图的文件夹

`/sdcard/screenshot/` 放所有固件和 Launcher 的截图（[SCREENSHOTS.zh-CN.md](SCREENSHOTS.zh-CN.md)）：
`<日期>_<时间>_<固件>.png`（UTC）或 `shot-NNNN_<固件>.png`，每张先写成临时的 `.<名字>.tmp` 再改名；还有 `.upload-queue`，
记录还要上传的截图（`Q`、`U`、`S` 行）。只有 HAL 和 Launcher 往这里写，固件自己的代码不写（要截图就调用 `Screenshot::Take()`）。
这个文件夹属于用户：可以在电脑上随便删；还没上传就被删掉的截图会被跳过。

## Launcher 的文件夹

`/sdcard/Launcher/` 是 203 Launcher 的（它下载的固件、它的设置文件、分区备份、字库）。固件不读也不写那里；Launcher
自己把它原来放在卡根目录的文件搬到了那里（203-launcher）。

## 在电脑上

鸣片通过 USB 连着、运行着基于 CardenzaHAL 的固件时，`203cli board files` 可以读写它的卡（`docs/usb-dev.md`）：
`203cli board files ls Apps/<AppName>`、`203cli board files get Apps/<AppName>/Logs/log.txt`。插在电脑读卡器里的卡也是同样的文件夹。

网页版（`tools/cardenza_web.py`）也有一张挂在 `/sdcard` 的卡，存在浏览器里：同样的路径都能用。

### 作为 U 盘借给电脑

编进了 `CONFIG_CARDENZA_HAL_USB_DRIVE` 的固件可以把卡借给电脑（`USB::Drive::Share`，
[`usb/drive.h`](https://github.com/203-Systems/CardenzaHAL/blob/main/usb/drive.h)）：电脑看到整张卡，包括每个固件的文件夹和
Launcher 的文件夹，而在卡回来之前固件什么也看不到。借出期间 `Storage::LentToComputer()` 为真，`/sdcard` 下的所有文件操作都会失败：
共享时不要在卡上留着打开的文件（监听函数收到 `State::Starting` 时就是关闭的时机），卡回来（`State::Off`）后重新读一遍设置，因为
用户可能改过。把那时看到的卡当作刚从电脑读卡器里拿出来的：文件可能新增、改动或者不见了，拷到一半拔线可能留下被截断的文件。通过文件库
（`storage/files.h`）写文件，就不怕这些。

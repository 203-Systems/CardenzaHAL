# 输出电平：固件自己该放多响

[`audio/level.h`](../audio/level.h) 和 [`audio/limiter.h`](../audio/limiter.h)，2027-01-02 起（用户：“有一些音量是不统一的。至少单复音，我希望我们会有一个参考的输出值”）。
[English](LEVELS.md)

插孔里有多响，由两样东西决定：

| | 归谁 | 固件要做什么 |
| --- | --- | --- |
| 板子的音量：编解码器里的增益 | 用户的，所有固件共用一个设置（[SETTINGS.md](SETTINGS.md)） | 什么都不用做：`CardenzaHAL::Init` 会用上 |
| 写进 I2S 的采样 | 固件的 | 按下面的参考值放 |

只有第二样在每个固件里差不多，第一样的同一档才到处一样响。所以每个固件都以下面的值为准，量的是**写进 I2S 的采样**：

| 在响的是什么 | 参考值 | 合格范围 |
| --- | --- | --- |
| **能弹和弦的乐器，弹一个音**（按住中央 C，力度 100） | **-18 dBFS RMS** | -21 到 -15 |
| **一次只响一个音的乐器，弹一个音**（主音、贝斯、吹管模型） | **-15 dBFS RMS** | -18 到 -12 |
| **全部一起响**：四个音的和弦、一段律动、整首歌、游戏的音乐加音效 | **-12 dBFS RMS** | -15 到 -9 |
| 单独一下鼓 | 峰值约 -6 dBFS | |
| 任何时候的峰值 | **不超过 -1 dBFS**，由限幅器压住 | |

dBFS RMS 按 16 位采样算：32768 是 0 dBFS，所以满幅正弦波是 -3。左右声道合在一起，取最响的 400 毫秒。`audio/level.h` 里的名字：`kPolyNoteDb`、`kMonoNoteDb`、`kMixDb`、`kHitPeakDb`、`kPeakDb`、`kToleranceDb`。

## 为什么是这些值

- 它们互相对得上：四个不相干的音是一个音的四倍功率，多 6 dB，-18 正好变成 -12。
- CardenzaSynth 就在这里：演示歌里的贝斯、电钢琴、颤音琴单音 -18 到 -20，四个音 -12 到 -15，整首演示歌 -11.5（2027-01-02，按下面的办法量的；它自己的限幅器让峰值到 -0.3）。
- 板子的默认音量 -42 dB，是戴着耳机用 -10 dBFS RMS 的音乐听着定下来的。固件在 -12 时，用默认音量听正舒服，还留一点余地。

有参考值之前发布的固件（社区里的 15 个乐器，用网页模拟器，2027-01-02）：单音从 -14 到 -25 dBFS RMS，播放时从 -11 到 -21。差 10 dB 听起来大约就是响一倍：换一个固件就得重新调音量，而且下一个可能在耳机里响得吓人。

## 怎么做到

- **每个音色定好自己的电平，然后不再动它。** 每个预设带一个自己的电平，把它拉到参考值，预设之间也就一样响。先量，再乘上 `Level::GainTo(Level::kPolyNoteDb, 量到的值)`。
- **不要除以声部数。** 八个声部的合成器给每个声部八分之一，单音就低了 18 dB，太小。除以“此刻在响的声部数”也不行：按住的音会在下一个音进来时突然变小。单音的电平固定，和弦就该比单音响，真乐器也是这样。
- **多出来的交给 HAL 的限幅器。** 同时六个、十个音，或者很响的效果会超。混音用 `float`（直接把 `int16_t` 相加会回绕或削顶），最后一步用 `Audio::Limiter`：它把峰值压在 -1 dBFS，同时把混音转成写 I2S 的 16 位采样，所以没有理由把单音压小。-1 以下的原样通过，只晚 1.5 毫秒。

  ```cpp
  #include "audio/limiter.h"

  static CardenzaHAL::Audio::Limiter limiter;      // 归音频任务，整个输出一个

  limiter.Process(mix, pcm, frames);               // 进 float 立体声，出 int16_t 立体声
  i2s_channel_write(tx, pcm, frames * 4, &written, portMAX_DELAY);
  ```

  单音 -18 时（`tests/limiter_test.cpp`）：一个音 -18.0，两个 -14.9，四个 -11.9，六个 -10.3，十个 -10.1 dBFS RMS，没有一个采样削顶。`GainNow()` 一直远小于 1，说明混音本身太响。
- **不要用板子的音量来补。** `Audio::SetVolume` 和 `Settings::Set(Id::Volume, …)` 是用户的：声音小，说明混音低了。固件自己的总音量从参考值开始。
- **不要一上来就满。** 用几毫秒淡入；测试音、开机声最多 -18。
- 播放外来声音的固件（播放器、USB 声卡）原样通过：音乐母带本来就在 -12 附近或更响。效果器开和关的响度相差不超过 3 dB。

## 怎么检查

**在浏览器里**，不用板子：编译网页模拟器（`cardenza.py build --web`），打开它，弹，然后在页面的控制台里：

```js
cardenzaSim.level()   // {rmsDb: -18.2, peakDb: -9.4, seconds: 3.1}：从上一次调用到现在
```

先调用一次清零；按住一个音一秒，再调用；然后是四个音的和弦；最后是这个固件能放的最满的内容。板子的音量在默认档或更高时，读到的就是写进 I2S 的电平。AI 可以用 `cardenzaSim.key(x, y, down)` 自己按键。

**在板子上**，开发用的编译里：量写出去的采样，打到日志。

```cpp
#include "audio/level.h"
namespace Level = CardenzaHAL::Audio::Level;

Level::Meter meter;                       // 归音频任务

meter.Add(pcm, frames);                   // 紧挨着 i2s_channel_write 之前
if (++blocks % 512 == 0)                  // 约每 3 秒
{
    const Level::Reading r = meter.Take();
    ESP_LOGI(kTag, "level: %.1f dBFS RMS, peak %.1f, %u clipped", r.rmsDb, r.peakDb, static_cast<unsigned>(r.clipped));
}
```

`Level::Judge(reading, Level::kMixDb)` 直接给出 `TooQuiet`（太小）、`Right`（合格）、`TooLoud`（太响）或 `Clips`（削顶）。它每个采样都要乘一次：给用户的版本里不要留。

RMS 不等于听感：同样 -15，低沉的贝斯听着比明亮的主音小。上下各 3 dB 就是留给这个的：最后一点用耳朵，对着 CardenzaSynth 调。

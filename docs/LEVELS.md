# Output level: how loud a firmware should play

[`audio/level.h`](../audio/level.h) and [`audio/limiter.h`](../audio/limiter.h), since 2027-01-02 (the user: "有一些音量是不统一的。至少单复音，我希望我们会有一个参考的输出值").
[中文](LEVELS.zh-CN.md)

Two things decide how loud the jack is:

| | Whose | What a firmware does |
| --- | --- | --- |
| The board's volume: a gain in the codec, on what the firmware writes | the user's, one setting for every firmware ([SETTINGS.md](SETTINGS.md)) | nothing: `CardenzaHAL::Init` applies it |
| The samples written to I2S | the firmware's | plays at the reference below |

The first only means the same loudness everywhere when the second is about the same in every firmware. So each one aims
for these, **at the samples it writes to I2S**:

| What sounds | Reference | Right between |
| --- | --- | --- |
| **One note of an instrument that plays chords** (middle C held, velocity 100) | **-18 dBFS RMS** | -21 and -15 |
| **One note of an instrument that plays one note at a time** (a lead, a bass, a wind model) | **-15 dBFS RMS** | -18 and -12 |
| **Everything at once**: a four-note chord, a groove, a song, a game's music with its effects | **-12 dBFS RMS** | -15 and -9 |
| A single drum hit | peak about -6 dBFS | |
| Any peak | **at most -1 dBFS**, held there by a limiter | |

dBFS RMS of 16-bit samples: 32768 is 0 dBFS, so a full-scale sine is -3. Both channels together, over the loudest
400 ms. In `audio/level.h`: `kPolyNoteDb`, `kMonoNoteDb`, `kMixDb`, `kHitPeakDb`, `kPeakDb`, `kToleranceDb`.

## Why these

- They fit together. Four unrelated notes carry four times the power of one, 6 dB more: -18 becomes -12.
- CardenzaSynth plays there: one note of its demo's bass, e-piano and vibes -18 to -20, four notes -12 to -15, the demo
  song -11.5 (measured 2027-01-02, as below; its own limiter lets peaks go to -0.3).
- The board's default volume, -42 dB, was chosen by ear on headphones with music at -10 dBFS RMS. At -12 a firmware is
  comfortable there, and a little on the safe side.

What was published before there was a reference (fifteen instruments in the community, their simulators, 2027-01-02): one note
from -14 to -25 dBFS RMS, a playing groove from -11 to -21. Ten decibels is about twice as loud: going from one
firmware to the next, people had to reach for the volume, and the next one could be far too loud on headphones.

## How to get there

- **Set each sound's level, then leave it.** Every preset has a level of its own that brings it to its reference, so
  presets are as loud as each other too. Measure it, and multiply by `Level::GainTo(Level::kPolyNoteDb, measuredDb)`.
- **Never divide by the number of voices.** Eight voices that get an eighth each are 18 dB down: a single note is then
  far too quiet. Dividing by the voices that sound right now is no better: held notes duck when another starts. Keep a
  note's level fixed and let chords be louder than notes, as on any instrument.
- **The HAL's limiter takes the rest.** Six or ten notes at once, or a loud effect, go over. Mix in `float` (adding
  `int16_t` samples wraps or clips) and make `Audio::Limiter` the last step: it holds the peaks at -1 dBFS and turns the
  mix into the 16-bit samples for I2S, so there is no reason to keep single notes low. What is under -1 passes as it is,
  1.5 ms later.

  ```cpp
  #include "audio/limiter.h"

  static CardenzaHAL::Audio::Limiter limiter;      // the audio task's, one for the whole output

  limiter.Process(mix, pcm, frames);               // float stereo in, int16_t stereo out
  i2s_channel_write(tx, pcm, frames * 4, &written, portMAX_DELAY);
  ```

  With notes at -18 (`tests/limiter_test.cpp`): one -18.0, two -14.9, four -11.9, six -10.3, ten -10.1 dBFS RMS, never
  a clipped sample. `GainNow()` far below 1 all the time means the mix itself is too loud.
- **Never make up for it with the board's volume.** `Audio::SetVolume` and `Settings::Set(Id::Volume, …)` are the user's: too
  quiet means a low mix. A level of your own (a mixer's master) starts at the reference.
- **Nothing starts at full.** Fade in over a few milliseconds; a test tone or a boot sound is at most -18.
- A firmware that plays what it does not know (a player, a USB sound card) passes it at unity: music comes mastered
  near or above -12. Effects keep the level: bypassed and not, within 3 dB.

## Checking it

**In the browser**, with no board: build the simulator version (`cardenza.py build --web`), serve it, play, and in the
page's console:

```js
cardenzaSim.level()   // {rmsDb: -18.2, peakDb: -9.4, seconds: 3.1}: since the last call
```

Call it once to clear it, hold one note for a second, call it again; then a chord of four; then the fullest thing the
firmware can play. It reads what was written to I2S at the board's default volume or above; an agent can drive it with
`cardenzaSim.key(x, y, down)`.

**On the board**, in a development build: measure what you write and log it.

```cpp
#include "audio/level.h"
namespace Level = CardenzaHAL::Audio::Level;

Level::Meter meter;                       // the audio task's

meter.Add(pcm, frames);                   // right before i2s_channel_write
if (++blocks % 512 == 0)                  // about every 3 s
{
    const Level::Reading r = meter.Take();
    ESP_LOGI(kTag, "level: %.1f dBFS RMS, peak %.1f, %u clipped", r.rmsDb, r.peakDb, static_cast<unsigned>(r.clipped));
}
```

`Level::Judge(reading, Level::kMixDb)` says `TooQuiet`, `Right`, `TooLoud` or `Clips`. The meter multiplies every sample:
leave it out of what users get.

RMS is not loudness: a deep bass at -15 sounds quieter than a bright lead at -15. The 3 dB each way are for that: set
the last of it by ear, next to CardenzaSynth.

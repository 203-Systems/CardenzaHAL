# Audio samples from the SD card

[简体中文](SAMPLES.zh-CN.md)

CardenzaHAL reads audio files, from the card or from memory, into the RAM a firmware chooses: what a file holds
(`Probe`), all of it or a part as int16, float or its own samples (`Load`), frames anywhere in a file too long for RAM
(`Stream`), and any file made a plain PCM16 WAV on the card (`Transcode`). The user's request, 2026-12-06: "hal也要加入
采样类的库,让固件很方便可以读取到sd卡采样和解析进入需要的内存池", and "我希望它可以做到支持多种格式。尽可能做到完善".

Headers, included from the HAL's root:

- [`sample/sample.h`](../sample/sample.h): what a firmware includes. Files by path on the card, the board's RAMs
  (`BoardHeaps()`, ESP-IDF's `heap_caps`).
- [`sample/sample_reader.h`](../sample/sample_reader.h): the library itself, pure C++ (no ESP-IDF): any `Source` (a
  file, `MemorySource` for a file in flash or RAM), any `Heaps`, an `Allocator` of the firmware's. Host tests and
  simulators build it.
- [`sample/file_source.h`](../sample/file_source.h): `FileSource` and `FileWriter`, files through POSIX descriptors.

## The short version

```cpp
#include "sample/sample.h"

namespace Sample = CardenzaHAL::Sample;

// A drum hit, whole, as mono int16 in PSRAM (256 KB of PSRAM always left free).
Sample::Sample kick;
Sample::LoadOptions options;
options.conversion = {Sample::Type::Int16, Sample::Channels::Mono};
if (Sample::Error error = Sample::Load("Samples/kick.flac", kick, options); error != Sample::Error::None)
    ESP_LOGW("app", "kick: %s", Sample::ErrorText(error));   // "file not found", "no memory", ...
// kick.Int16(), kick.Frames(), kick.SampleRate(), kick.FileInfo().loop, kick.FileInfo().rootNote

// A long one, read as it plays: a task of the firmware's (below the audio) fills a cache the audio thread reads.
Sample::Stream stream;
Sample::StreamOptions streamOptions;
streamOptions.conversion = {Sample::Type::Int16, Sample::Channels::Stereo};
Sample::Open("Samples/pad.wav", stream, streamOptions);
int16_t block[1024 * 2];
uint32_t got = 0;
stream.Read(48000, block, 1024, got);   // 1024 stereo frames from frame 48000
stream.ReadNext(block, 1024, got);      // and the next 1024
```

A path is absolute (`/sdcard/...`) or relative to the firmware's folder on the card (`Storage::AppPath`:
`Samples/kick.flac` is `/sdcard/Apps/<AppName>/Samples/kick.flac`, docs/SD-CARD.md). Everything reads on the
calling task. **Never call it from the audio thread or an interrupt**: a card read takes milliseconds, a FLAC or
Vorbis file is opened in tens of milliseconds. [`examples/sample_check`](../examples/sample_check) runs every step on
the files of a card folder and logs what each took.

## Formats

| File | Codecs | Loops, root note, markers |
| --- | --- | --- |
| WAV (RIFF) | PCM 8 (unsigned), 16, 24, 32-bit and anything between (12 bits in 16, ...); float 32 and 64; A-law; mu-law; IMA ADPCM (DVI); MS ADPCM; any of them in `WAVE_FORMAT_EXTENSIBLE` | `smpl` (forward, ping-pong, backward loops; MIDI unity note and fraction), `inst`, `cue ` |
| RIFX | the same, big-endian | the same |
| RF64, BW64 | the same, files past 4 GB (`ds64`) | the same |
| Wave64 (Sony) | the same | the same |
| AIFF | PCM 8 to 32-bit (signed, big-endian) | `INST` (sustain loop, base note, detune), `MARK` |
| AIFF-C | `NONE`, `twos`, `sowt` (little-endian), `fl32`, `fl64`, `ulaw`, `alaw`, `ima4` (Apple IMA4) | the same |
| FLAC, Ogg FLAC | 4 to 32-bit, up to 8 channels (dr_flac) | `LOOPSTART` with `LOOPLENGTH` or `LOOPEND` comments |
| MP3 | MPEG-1, 2, 2.5 layers I, II, III (dr_mp3, minimp3); ID3v2 tags skipped; gapless with LAME's tag | none |
| Ogg Vorbis | up to 32 channels (stb_vorbis) | `LOOPSTART` with `LOOPLENGTH` or `LOOPEND` comments |

Not read: Opus, Speex and other Ogg streams (`Unsupported`), AAC / M4A, WMA, Apple's ALAC and anything else
(`NotAudio`). Up to 32 channels and 768 kHz; sample rates are kept as they are (no resampling: a firmware that plays
at 44.1 kHz steps through a 48 kHz sample at its own rate). FLAC, MP3 and Vorbis can each be left out of a build
(below).

What a file holds is `Info`: container and codec, the samples' own format (`Info::format`: what `Type::Native`
gives), channels, sample rate, bits, frames (MP3: without the encoder's delay and padding when LAME's tag says them),
where the data is, the first loop (`end` is the frame after the loop's last one: `smpl`'s inclusive end plus one)
and how many loops there are, the root note and its fine tuning in cents, the first 8 markers, and what a seek
costs (`Info::seeking`, below).

## What samples become

`Conversion` says what each frame is turned into while the file is read, a block at a time (no second copy of the
sample is ever made):

- `Type::Int16`, `Type::Float32` (-1 to 1) or `Type::Native` (the file's own samples, nothing lost: `Info::format`,
  little-endian whatever the file's order).
- `Channels::Keep`, `Mono` (the channels' mean), `Stereo` (mono on both sides, more channels: the first two) or
  `Pick` (one channel, `pick` from 0).

Narrowing rounds to nearest and clamps; floats are clamped to -1..1 and NaN is silence. 16-bit to 16-bit is a copy.

## Memory

Where the samples go is `LoadOptions::pool`:

| Pool | |
| --- | --- |
| `Any` (default) | PSRAM when the heap has PSRAM, else internal RAM. Never internal RAM because PSRAM is full. |
| `Psram`, `Internal` | that one only. Internal RAM for what an interrupt or the flash-write path must read. |
| `Allocator` | the firmware's own (`Work::allocator`: an arena, a pool of fixed blocks). |
| `Buffer` | the firmware's buffer (`buffer`, `bufferBytes`, aligned to 4): nothing allocated for the samples. |

Every block is checked before it is asked for: the free room minus the block must stay at or above a floor
(`psramFloor`, 256 KB; `internalFloor`, 24 KB) and the largest free block must hold it. A refusal is
`Error::NoMemory`, never an abort, and everything allocated so far is given back. A `Sample` frees its block when it
is destroyed (`Release()` hands it over).

The library's own memory:

- **The bounce block**: the card's DMA cannot reach PSRAM, so files are read in whole sectors into a block of
  internal DMA-capable RAM (4 KB by default, 1 KB when that does not fit; or the firmware's own, `Work::bounce`) and
  copied from there to where they go. Taken for the call and given back; a stream keeps it until it closes. A
  `MemorySource` is read in place, without one.
- **The work pool** (`Work::workPool`, `Any` by default): what a decoder keeps while a file is open. Measured on the
  host for the test files (the board's 32-bit pointers make it a little less):

| Codec | While open | For the moment it opens |
| --- | --- | --- |
| PCM, float | 0.4 KB | |
| A-law, mu-law | 4.5 KB | |
| IMA, MS ADPCM | 6 KB | |
| Apple IMA4 | 1 KB, and 0.75 KB (stereo) of places to seek from once it seeks | |
| FLAC | 25 KB | |
| Ogg FLAC | 90 KB | 155 KB |
| MP3 | 53 KB (+ 24 bytes a seek point) | |
| Ogg Vorbis | 110 to 170 KB (stereo, quality 4 to 9) | up to half as much again |

Nothing is allocated per block once a file is open, and nothing is static apart from what the Kconfig options say.

## Streams

`Stream` is for samples too long to load: `Read(frame, destination, frames, got)` converts frames from anywhere,
`ReadNext` goes on from where the last read ended. A stream holds its file open: the HAL mounts the card with room
for 5 open files (`storage/storage.cpp`), so a firmware streams a few files at once, not dozens. It is not for the
audio thread: read ahead on a task of the firmware's into a cache the audio reads, and keep that task below the
audio. One stream is one task's (no lock inside).

What reading somewhere else than the next frame costs, `Info::seeking`:

| Codec | `seeking` | A read elsewhere |
| --- | --- | --- |
| PCM, float, A-law, mu-law | `Instant` | one read |
| IMA, MS ADPCM in WAV | `Instant` | one read, decoded from the start of its block |
| Apple IMA4 | `Search` | each packet goes on from the one before: decoded from the nearest of up to 64 places the stream remembers as it reads |
| FLAC, Ogg FLAC | `Search` | its seek table, else a search of its frames |
| Ogg Vorbis | `Search` | a search of its pages |
| MP3 | `FromStart`, or `Search` with `StreamOptions::mp3SeekPoints` | backwards: decodes again from the start; with seek points (made when the stream opens, one pass over the frame headers): from the nearest |

Every seek is exact: the frame asked for is the frame read.

## Transcode: compressed to PCM on the card

`Transcode(from, to)` writes any file this library reads as a 16-bit PCM WAV, with `smpl` for its loop and root
note (moved to the part written), `Channels` as asked (`Mono` or `Stereo` for a file a firmware will stream), a part
of it (`firstFrame`, `frameCount`), and `progress` after each block (return false to stop: `Error::Cancelled`). It
writes through the file library's `AtomicWriter` ([SD-CARD.md](SD-CARD.md#rules-for-files)): `<to>.tmp`, synced, then
put in place, so a file already at `to` is replaced only once the new one is whole, the power going at any moment
leaves the old file or the new one, and the `.tmp` is removed after a failure or a cancel. `from` may be `to`. The header is 512 bytes so the samples start on a sector. For a firmware that streams
compressed samples: transcode once, stream the WAV (`Instant` seeks, no decoder memory).

## Stack

A decoder runs on the calling task's stack, and some take a lot of it. Before it opens or decodes a file the library
compares what the task has left (`Heaps::StackLeft()`: on the board the stack pointer's distance from the task's
stack end) with what that format needs, and says `Error::StackTooSmall` rather than run over the stack:

| Step | Needs (-O2, -Os, -Og) | Without optimisation (-O0) |
| --- | --- | --- |
| Opening WAV, AIFF | 3 KB | 4.5 KB |
| Opening MP3 | 5 KB | 6.5 KB |
| Opening Ogg Vorbis | 7.5 KB | 9 KB |
| Opening FLAC | 8 KB | 21 KB |
| Reading PCM (and Transcode's writes) | 2.5 KB | 4 KB |
| Reading ADPCM, FLAC | 3.5 KB | 5 KB, 18 KB |
| Reading MP3 | 4 KB | 6 KB |
| Reading Ogg Vorbis | 6 KB | 8.5 KB |

These are below the call, so a task that loads any format needs about 9 KB of stack plus its own (12 KB in
`examples/sample_check`). `app_main`'s 3.5 KB (ESP-IDF's default) is too little for anything but PCM. They come from
the compiler (xtensa GCC 13.2 of ESP-IDF 5.3.5, `-fstack-usage -fcallgraph-info`: each decoder's deepest path, the
larger of -O2, -Os and -Og) plus 2 KB for a read callback, the card's driver below it (about 1 KB) and an
interrupt's frame: `sample/internal/decoding.h`, to be measured again when a decoder or ESP-IDF changes. A stack of
the firmware's that is not the task's (`esp_execute_shared_stack_function`) is not checked.

## Errors

`Error` with `ErrorText(error)` (a few words for a log or the screen):

| Error | | What to do |
| --- | --- | --- |
| `NoCard` | the path is on the card and none is mounted, or it is lent to a computer | |
| `OpenFailed` | no such file, or it cannot be opened (Transcode: created) | |
| `ReadFailed`, `WriteFailed` | the card failed (WriteFailed: full?) | close what is open, then `Storage::CheckAfterIoError()` from the firmware's own task |
| `NotAudio`, `Unsupported` | not a format this library reads; one it knows but does not decode (Opus, a decoder left out) | `HasDecoder(codec)` says which are in |
| `Truncated`, `BadHeader`, `BadFormat`, `NoData`, `Corrupt` | the file is damaged or empty | |
| `NoMemory`, `BufferTooSmall`, `TooLong` | no room above the floor; the firmware's buffer; past 2^32 frames or 2 GB | a part (`firstFrame`, `frameCount`), a stream, or less (`Mono`, `Int16`) |
| `StackTooSmall` | the task's stack (above) | call it from a task with more |
| `BadArgument`, `Cancelled` | a channel the file lacks, a region outside it, an unaligned buffer; Transcode's progress said stop | |

A lossy file (MP3, Vorbis) loads what decodes, at most `Info::frames`; every other format loads exactly the frames
it says it has, or says `Truncated`.

## Build options and costs

menuconfig: CardenzaHAL > Samples, each decoder on by default. Nothing of the library is linked into a firmware that
does not call it; one that does gets (ESP-IDF 5.3.5, ESP32-S3):

| Part | Flash at -O2 (Performance) | at -Og (Debug, the default) | Static RAM |
| --- | --- | --- | --- |
| The library, WAV / AIFF and their codecs | 28 KB | 26 KB | 12 bytes |
| `CARDENZA_HAL_SAMPLE_FLAC` | 61 KB | 77 KB | 80 bytes |
| `CARDENZA_HAL_SAMPLE_MP3` | 29 KB | 27 KB | |
| `CARDENZA_HAL_SAMPLE_VORBIS` (with what it takes of the C library) | 38 KB | 35 KB | 1 KB internal (stb_vorbis's CRC table) |

A decoder left out reads its files as `Unsupported`; `HasDecoder()` says which are in.

## The decoders

FLAC, MP3 and Vorbis are decoded by single-file libraries kept in [`sample/third_party`](../sample/third_party)
exactly as their authors publish them (versions and licences in its README): dr_flac and dr_mp3 by David Reid
(minimp3 by Lion inside dr_mp3), stb_vorbis by Sean Barrett, all public domain with an MIT-style alternative
(MIT-0, MIT; minimp3 CC0); `licenses/` has their texts. They read through the library's callbacks over the bounce
block (stb_vorbis through a `FILE` of the library's own, `fopencookie`), allocate from the work pool, and are
configured in `sample/internal/config.h`: dr_mp3 reads ahead 16 KB instead of 64, stb_vorbis's Huffman tables are
256 entries a codebook instead of 1024 (48 KB less a file, and faster on the host). ESP-IDF builds stb_vorbis with
`-fno-expensive-optimizations`: at -O2 its GCC 13.2 stops with an internal compiler error in stb_vorbis's
`decode_residue`.

Decoded against FFmpeg 7.0 on the test files: MS ADPCM, Apple IMA4, A-law and mu-law bit for bit; IMA ADPCM bit for
bit with the IMA's reference decoder (as libsndfile; FFmpeg's multiplication differs by a few LSB); FLAC bit for
bit with the source; MP3 (layers II and III) and Vorbis within the codecs' own error (22 to 34 dB SNR at 32 to
128 kbit/s).

## Tests

- [`tests/sample_test.cpp`](../tests/sample_test.cpp) (CTest `CardenzaSampleTests`, with AddressSanitizer and
  UBSan on GCC and Clang): every format and codec against reference PCM, every conversion for 1, 2, 3 and 8
  channels, files built chunk by chunk (loops, markers, odd chunk orders, RIFX, extensible), pools and floors
  with a fake heap that fails each allocation in turn, the bounce block's reads, streams read at random places
  against the whole load, Transcode, a card that fails mid-file, the stack check, and damaged files (cut short at
  steps through each file, random bit flips). `CardenzaSampleNoDecoderTests` is the build without the three decoders.
- [`tests/sample_fixtures`](../tests/sample_fixtures): the test files, made by `make_fixtures.py` (Python and
  FFmpeg, every byte reproducible) from a signal it writes itself.
- [`examples/sample_check`](../examples/sample_check): on the board or in the browser, every file of a card folder
  probed, loaded, streamed and one transcoded. CI boots its web build with the test files on the card
  (`tests/web/boot_test.mjs --put`).

Not yet measured on a board: how long each format takes to load and seek from a real card. `examples/sample_check`
logs it.

#pragma once

// Audio samples from files: what a file holds (Probe), the whole sample or a part of it in the memory pool a
// firmware chooses (Load), frames at any position for samples too long for RAM (Stream), and any file made a
// plain PCM16 WAV (Transcode), for compressed samples a firmware then streams. The user's request, 2026-12-06:
// "hal也要加入采样类的库,让固件很方便可以读取到sd卡采样和解析进入需要的内存池" and "我希望它可以做到支持多种格式。
// 尽可能做到完善". The guide is docs/SAMPLES.md.
//
// Formats: WAV (PCM 8/16/24/32-bit, float 32/64, A-law, mu-law, IMA ADPCM, MS ADPCM, WAVE_FORMAT_EXTENSIBLE),
// RIFX, RF64 / BW64, Wave64, AIFF and AIFF-C (PCM either way round, float, A-law, mu-law, Apple IMA4), FLAC and
// Ogg FLAC (dr_flac), MP3 (dr_mp3) and Ogg Vorbis (stb_vorbis). The three decoders can each be left out
// (menuconfig: CardenzaHAL > Samples). Loops and root notes from `smpl`, `inst`, AIFF's INST / MARK and the
// LOOPSTART / LOOPLENGTH / LOOPEND comments of FLAC and Ogg Vorbis; markers from `cue ` and MARK.
//
// This header is pure (no ESP-IDF): host tests and simulators build it, over any Source and any Heaps. The
// board's side, files on the card and its heaps, is sample/sample.h, which a firmware includes.
//
// Rules it keeps (the board's, docs/developing.md): files are read through a small block of internal,
// DMA-capable RAM (the bounce block) and copied from there, so the card's DMA never aims at PSRAM; large
// blocks are checked against the pool's free room and a floor before they are asked for, and a failure is an
// error code, never an abort; nothing here may run on the audio thread or from an interrupt: everything reads
// the file on the calling task, which a firmware keeps below its audio.

#include <cstddef>
#include <cstdint>
#include <memory>

namespace CardenzaHAL::Sample {

    inline constexpr std::size_t kBounceBytes = 4096;               // the bounce block's size by default: 8 sectors a read
    inline constexpr std::size_t kMinBounceBytes = 1024;            // the least it may be
    inline constexpr std::size_t kPsramFloorBytes = 256 * 1024;     // PSRAM left free by default
    inline constexpr std::size_t kInternalFloorBytes = 24 * 1024;   // internal RAM left free by default
    inline constexpr uint16_t kMaxChannels = 32;
    inline constexpr uint32_t kMaxSampleRate = 768000;
    inline constexpr uint8_t kMaxMarkers = 8;                       // Info keeps the first ones
    inline constexpr uint8_t kNoRootNote = 0xFF;

    enum class Error : uint8_t {
        None = 0,
        BadArgument,     // a null pointer, a channel the file lacks, a region outside it, an unaligned buffer
        NoCard,          // the path is on the SD card and no card is mounted (or it is lent to a computer)
        OpenFailed,      // no such file, or it cannot be opened (or created, for Transcode)
        ReadFailed,      // the card failed while reading: close what is open, then Storage::CheckAfterIoError()
        WriteFailed,     // Transcode: the card refused a write (full?)
        NotAudio,        // none of the formats this library reads
        Truncated,       // the file ends before what it says it holds
        BadHeader,       // its structure does not hold together (sizes, duplicated or missing chunks, too many)
        BadFormat,       // impossible values (no channels, a sample rate of 0, a frame size that does not match)
        Unsupported,     // a real format this library does not decode, or one left out in menuconfig
        NoData,          // no audio in it
        Corrupt,         // compressed data that does not decode
        TooLong,         // more than this library or the memory's addresses can hold (2^32 frames, 2 GB)
        NoMemory,        // no room in the pool asked for above its floor, for the samples or for a decoder
        BufferTooSmall,  // the caller's buffer (Pool::Buffer)
        Cancelled,       // Transcode: the progress callback said stop
        StackTooSmall,   // the calling task has less stack left than this format needs (Heaps::StackLeft, the table in
                         // docs/SAMPLES.md): call it from a task with more
    };
    // A few words for a log line or the screen ("file ends early", "no memory").
    const char* ErrorText(Error error);

    enum class Container : uint8_t { Wav, Rifx, Rf64, Wave64, Aiff, Aifc, Flac, OggFlac, Mp3, OggVorbis };
    enum class Codec : uint8_t { Pcm, Float, ALaw, MuLaw, ImaAdpcm, MsAdpcm, AppleIma4, Flac, Mp3, Vorbis };
    const char* ContainerName(Container container);  // "WAV", "RF64", "AIFF-C", "Ogg Vorbis", ...
    const char* CodecName(Codec codec);              // "PCM", "IMA ADPCM", "MP3", ...
    // Whether this build decodes the codec: FLAC, MP3 and Vorbis can be left out in menuconfig (CardenzaHAL > Samples);
    // their files are then Unsupported. Everything else is always there.
    bool HasDecoder(Codec codec);

    // How samples are stored in memory: interleaved frames, little-endian (the processor's order).
    enum class Format : uint8_t {
        U8,   // unsigned 8-bit, 128 is silence (WAV's 8-bit)
        S8,   // signed 8-bit (AIFF's)
        S16,
        S24,  // three bytes a sample
        S32,
        F32,  // IEEE float, -1..1
        F64,
    };
    std::size_t FormatBytes(Format format);

    enum class LoopMode : uint8_t { None, Forward, PingPong, Backward };

    // A loop of the file, in frames of the file: from `start` to the frame before `end`.
    struct Loop {
        LoopMode mode = LoopMode::None;
        uint32_t start = 0;
        uint32_t end = 0;        // the frame after the loop's last one (smpl's end is inclusive: this is it + 1)
        uint32_t playCount = 0;  // smpl's: 0 forever
    };

    // A named place in the file (WAV `cue `, AIFF MARK), in frames.
    struct Marker {
        uint32_t id = 0;
        uint32_t frame = 0;
    };

    // What it costs to start reading somewhere else (Stream::Read at a frame that is not the next one).
    enum class Seeking : uint8_t {
        Instant,    // PCM, float, A-law, mu-law, IMA and MS ADPCM in WAV: one read (ADPCM decodes from the start of
                    // its block)
        Search,     // FLAC (its seek table, else a search of its frames), Ogg Vorbis (a search of its pages),
                    // MP3 with a seek table (StreamOptions::mp3SeekPoints), Apple IMA4 (each packet goes on from the
                    // one before: decoded from the nearest of the places it remembers as it reads): exact, a few
                    // reads and some decoding
        FromStart,  // MP3 without a seek table: a seek backwards decodes again from the start (exact, slow)
    };

    struct Info {
        Container container = Container::Wav;
        Codec codec = Codec::Pcm;
        // What Conversion's Type::Native gives: the file's own samples for PCM and float, what the codec decodes
        // to for the others (S16 for A-law, mu-law, ADPCM and MP3, the file's bit depth for FLAC, F32 for Vorbis).
        Format format = Format::S16;
        bool bigEndian = false;   // the file stores its samples big-endian (AIFF, RIFX); in memory they never are
        uint16_t channels = 0;
        uint16_t bits = 0;        // significant bits a sample in the file (12 for 12-bit in 16; 4 for ADPCM; 0 lossy)
        uint32_t sampleRate = 0;  // Hz (AIFF's fractional rates rounded down)
        uint32_t frames = 0;      // MP3: from its Xing / Info header or a count of its frames, without encoder delay
        uint32_t channelMask = 0; // WAVE_FORMAT_EXTENSIBLE's speaker positions; 0 when the file does not say
        uint64_t dataOffset = 0;  // where the encoded data starts in the file (the first frame for PCM)
        uint64_t dataBytes = 0;   // how many bytes it has (0 for FLAC, MP3, Vorbis: the whole file)
        uint32_t blockBytes = 0;  // PCM: one frame; ADPCM: one block
        uint32_t blockFrames = 0; // frames in a block (1 for PCM)
        Seeking seeking = Seeking::Instant;
        Loop loop;                // the file's first loop, mode None when it has none
        uint8_t loopCount = 0;    // loops the file has (Info keeps the first)
        uint8_t rootNote = kNoRootNote;  // the MIDI note it sounds played as it is (smpl, inst, INST), else kNoRootNote
        int8_t pitchCents = 0;    // and how far above that note, in cents (smpl's fraction, INST's detune negated)
        uint8_t markerCount = 0;
        Marker markers[kMaxMarkers];

        uint32_t DurationMs() const;
        float Seconds() const;
    };

    enum class Type : uint8_t {
        Int16,    // S16
        Float32,  // F32, -1..1
        Native,   // Info::format: no conversion, nothing lost
    };
    enum class Channels : uint8_t {
        Keep,    // all of the file's channels, interleaved
        Mono,    // their mean
        Stereo,  // mono on both sides, stereo as it is, more channels: the first two (front left, front right)
        Pick,    // one of them: Conversion::pick
    };
    // What samples become as they are read: converted a block at a time, while the file is read.
    struct Conversion {
        Type type = Type::Int16;
        Channels channels = Channels::Keep;
        uint16_t pick = 0;  // Channels::Pick: 0 is the first (left)
    };
    Format OutputFormat(const Info& info, const Conversion& conversion);
    uint16_t OutputChannels(const Info& info, const Conversion& conversion);
    std::size_t OutputFrameBytes(const Info& info, const Conversion& conversion);

    // The bytes of a file. Read may be asked for any offset; `got` is less than `bytes` only at the end.
    class Source {
    public:
        virtual ~Source() = default;
        virtual uint64_t Size() const = 0;
        virtual bool Read(uint64_t offset, void* destination, std::size_t bytes, std::size_t& got) = 0;
        // All of it in memory the processor reads (MemorySource): read in place, no bounce block.
        virtual const uint8_t* Data() const { return nullptr; }
    };

    // A file already in memory: a sample built into the firmware (EMBED_FILES, read from flash in place) or one
    // a firmware received. The memory must outlive whatever reads it.
    class MemorySource final : public Source {
    public:
        MemorySource(const void* data, std::size_t bytes) : data_(static_cast<const uint8_t*>(data)), bytes_(bytes) {}
        uint64_t Size() const override { return bytes_; }
        bool Read(uint64_t offset, void* destination, std::size_t bytes, std::size_t& got) override;
        const uint8_t* Data() const override { return data_; }

    private:
        const uint8_t* data_;
        std::size_t bytes_;
    };

    // Where Transcode writes its file: positional writes (the header is written again at the end).
    class Writer {
    public:
        virtual ~Writer() = default;
        virtual bool Write(uint64_t offset, const void* data, std::size_t bytes) = 0;
    };

    // The board's RAMs (sample/sample.h: BoardHeaps(), ESP-IDF's heap_caps), or a test's.
    enum class Heap : uint8_t {
        Psram,     // MALLOC_CAP_SPIRAM
        Internal,  // MALLOC_CAP_INTERNAL
        Dma,       // internal and DMA-capable: what the card reads into (the bounce block)
    };
    class Heaps {
    public:
        virtual ~Heaps() = default;
        virtual std::size_t TotalBytes(Heap heap) = 0;    // 0: this heap has none (no PSRAM in the heap)
        virtual std::size_t FreeBytes(Heap heap) = 0;
        virtual std::size_t LargestBlock(Heap heap) = 0;
        virtual void* Allocate(Heap heap, std::size_t bytes) = 0;  // aligned to 4 at least; null without room
        virtual void Free(void* block) = 0;
        // The calling task's stack left below this call, in bytes; SIZE_MAX when unknown (a test, a host). The
        // library compares it with what the format needs before it opens or decodes a file, and says StackTooSmall
        // rather than run over the stack.
        virtual std::size_t StackLeft() { return SIZE_MAX; }
    };

    // A firmware's own pool (Pool::Allocator): an arena, a pool of fixed blocks, a heap of its own. Blocks must be
    // aligned to 4 bytes (8 on a 64-bit host); null when it has no room.
    class Allocator {
    public:
        virtual ~Allocator() = default;
        virtual void* Allocate(std::size_t bytes) = 0;
        virtual void Free(void* block) = 0;
    };

    enum class Pool : uint8_t {
        Any,        // PSRAM when the heap has PSRAM, else internal RAM (never internal RAM because PSRAM is full)
        Psram,      // PSRAM only
        Internal,   // internal RAM only (what an interrupt or the flash-write path must read)
        Allocator,  // the firmware's Allocator
        Buffer,     // the firmware's buffer (samples only: LoadOptions::buffer)
    };

    // Where the library's own memory goes while it works, and how much of each RAM it leaves free. Every block is
    // checked first: free room minus the block must stay at or above the floor, and the largest free block must
    // hold it.
    struct Work {
        Pool workPool = Pool::Any;   // the decoders' state and blocks (FLAC, MP3, Vorbis, ADPCM: KB to tens of KB)
        std::size_t psramFloor = kPsramFloorBytes;
        std::size_t internalFloor = kInternalFloorBytes;
        Allocator* allocator = nullptr;  // Pool::Allocator, for the samples and/or the work
        // The bounce block: the firmware's own (internal, DMA-capable, aligned to 4: a static buffer, say), or one
        // of bounceBytes taken from internal DMA-capable RAM for the call and given back (1 KB when that does not
        // fit). Rounded down to whole 512-byte sectors.
        void* bounce = nullptr;
        std::size_t bounceBytes = kBounceBytes;
    };

    struct ProbeOptions : Work {};

    struct LoadOptions : Work {
        Conversion conversion;
        Pool pool = Pool::Any;        // where the samples go
        void* buffer = nullptr;       // Pool::Buffer: aligned to 4
        std::size_t bufferBytes = 0;
        uint32_t firstFrame = 0;      // a part of the file: from this frame
        uint32_t frameCount = 0;      // this many (0: to the end; held at the end)
    };

    struct StreamOptions : Work {
        Conversion conversion;
        // MP3 only: a seek table of up to this many points made when the stream opens (one pass over the file's
        // frame headers; 24 bytes a point, work pool), so Read anywhere is a short search. 0: none (a read
        // backwards decodes again from the start).
        uint32_t mp3SeekPoints = 0;
    };

    // Called after each block Transcode writes, on the calling task: false stops it (Error::Cancelled).
    using Progress = bool (*)(void* context, uint32_t framesDone, uint32_t framesTotal);

    struct TranscodeOptions : Work {
        Channels channels = Channels::Keep;  // Mono or Stereo for a cache file a firmware streams; Pick: `pick`
        uint16_t pick = 0;
        uint32_t firstFrame = 0;
        uint32_t frameCount = 0;  // 0: to the end
        Progress progress = nullptr;
        void* context = nullptr;
    };
    struct TranscodeResult {
        Info source;          // the file read
        uint32_t frames = 0;  // frames written
        uint16_t channels = 0;
        uint64_t bytes = 0;   // the WAV file's size
    };

    namespace Internal {
        struct Decoding;
        struct SampleAccess;
    }  // namespace Internal

    // A loaded sample: owns its block (Pool::Buffer: the caller's) and gives it back when destroyed (to the Heaps or
    // the Allocator it came from, which must outlive it).
    class Sample {
    public:
        Sample() = default;
        ~Sample() { Reset(); }
        Sample(Sample&& other) noexcept { *this = static_cast<Sample&&>(other); }
        Sample& operator=(Sample&& other) noexcept;
        Sample(const Sample&) = delete;
        Sample& operator=(const Sample&) = delete;

        explicit operator bool() const { return data_ != nullptr; }
        void* Data() { return data_; }
        const void* Data() const { return data_; }
        // The samples as int16 / float, null when they are another format.
        const int16_t* Int16() const { return format_ == Format::S16 ? static_cast<const int16_t*>(data_) : nullptr; }
        const float* Float32() const { return format_ == Format::F32 ? static_cast<const float*>(data_) : nullptr; }
        uint32_t Frames() const { return frames_; }
        uint16_t Channels() const { return channels_; }
        Format SampleFormat() const { return format_; }
        uint32_t SampleRate() const { return info_.sampleRate; }
        std::size_t FrameBytes() const { return channels_ * FormatBytes(format_); }
        std::size_t Bytes() const { return static_cast<std::size_t>(frames_) * FrameBytes(); }
        uint32_t FirstFrame() const { return firstFrame_; }  // where in the file it starts (LoadOptions::firstFrame)
        Pool Where() const { return where_; }                // Psram, Internal, Allocator or Buffer
        const Info& FileInfo() const { return info_; }

        void Reset();
        // Hands the block over: the caller frees it as it was allocated (BoardHeaps: heap_caps_free; the Allocator's
        // Free); a Buffer's block stays the caller's anyway.
        void* Release();

    private:
        friend struct Internal::SampleAccess;
        void* data_ = nullptr;
        Heaps* heaps_ = nullptr;
        Allocator* allocator_ = nullptr;
        Pool where_ = Pool::Any;
        Format format_ = Format::S16;
        uint16_t channels_ = 0;
        uint32_t frames_ = 0;
        uint32_t firstFrame_ = 0;
        Info info_;
    };

    // Frames at any position, converted as they are read, for samples too long to load. Each Read reads the file
    // on the calling task: a firmware reads ahead on a task of its own below the audio, into a cache the audio
    // thread reads (the audio thread never calls this). Not shared between tasks without a lock. The Heaps (and an
    // Allocator) must outlive it: it holds its bounce block and its decoder's memory until Close().
    class Stream {
    public:
        Stream();
        ~Stream();
        Stream(Stream&& other) noexcept;
        Stream& operator=(Stream&& other) noexcept;
        Stream(const Stream&) = delete;
        Stream& operator=(const Stream&) = delete;

        // `source` must outlive the stream; or the stream owns it.
        Error Open(Source& source, Heaps& heaps, const StreamOptions& options = {});
        Error Open(std::unique_ptr<Source> source, Heaps& heaps, const StreamOptions& options = {});
        // `frames` frames from `frame` into `destination` (OutputFrameBytes each). `got` is less only at the end of
        // the file (0 at or past it). The next frame costs nothing to find; another costs what Info::seeking says.
        Error Read(uint32_t frame, void* destination, uint32_t frames, uint32_t& got);
        // From where the last read ended.
        Error ReadNext(void* destination, uint32_t frames, uint32_t& got);
        uint32_t Position() const;
        bool IsOpen() const { return decoding_ != nullptr; }
        const Info& FileInfo() const { return info_; }
        const Conversion& GetConversion() const { return conversion_; }
        std::size_t FrameBytes() const { return OutputFrameBytes(info_, conversion_); }
        void Close();

    private:
        Error OpenOwned(Source& source, Heaps& heaps, const StreamOptions& options);
        Internal::Decoding* decoding_ = nullptr;
        std::unique_ptr<Source> owned_;
        Info info_;
        Conversion conversion_;
    };

    // What the file holds, without loading it. Reads its headers (FLAC, Vorbis: and a look at its end; MP3
    // without a Xing / Info header: every frame header, no decoding; FLAC without a length: decodes it once).
    Error Probe(Source& source, Heaps& heaps, Info& info, const ProbeOptions& options = {});

    // The file's samples (or the part LoadOptions names), converted, into the pool chosen. Reads and converts a
    // block at a time: the only large block is the sample's own (and a decoder's state, in the work pool).
    // Every format loads whole frames that match its Info::frames (MP3: what decodes, at most that).
    Error Load(Source& source, Heaps& heaps, Sample& sample, const LoadOptions& options = {});

    // Any file this library reads as a plain PCM16 WAV (header, then data from byte 512 so the card writes whole
    // sectors), written block by block from the bounce block, with `smpl` for the loop and root note when the
    // file had them (moved to the part written). The writer gets the header again at the end.
    Error Transcode(Source& source, Writer& writer, Heaps& heaps, const TranscodeOptions& options = {},
                    TranscodeResult* result = nullptr);

    // The PCM16 WAV header Transcode writes (512 bytes: RIFF, fmt, smpl when `loop` or `rootNote` say so, JUNK,
    // data) for `frames` frames. `header` must hold kWavHeaderBytes.
    inline constexpr std::size_t kWavHeaderBytes = 512;
    void MakeWavHeader(uint8_t* header, uint32_t frames, uint16_t channels, uint32_t sampleRate, const Loop& loop,
                       uint8_t rootNote, int8_t pitchCents);

}  // namespace CardenzaHAL::Sample

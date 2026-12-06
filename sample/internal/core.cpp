// sample/sample_reader.h's functions: Probe, Load, Stream and Transcode over any Source and Heaps. Pure (no ESP-IDF).

#include <algorithm>
#include <cstring>

#include "sample/internal/decoding.h"

namespace CardenzaHAL::Sample {

using namespace Internal;

const char* ErrorText(Error error)
{
    switch (error)
    {
    case Error::None: return "ok";
    case Error::BadArgument: return "bad argument";
    case Error::NoCard: return "no SD card";
    case Error::OpenFailed: return "cannot open file";
    case Error::ReadFailed: return "card read failed";
    case Error::WriteFailed: return "card write failed";
    case Error::NotAudio: return "not an audio file";
    case Error::Truncated: return "file ends early";
    case Error::BadHeader: return "broken header";
    case Error::BadFormat: return "impossible format";
    case Error::Unsupported: return "unsupported format";
    case Error::NoData: return "no audio in file";
    case Error::Corrupt: return "corrupt audio data";
    case Error::TooLong: return "file too long";
    case Error::NoMemory: return "no memory";
    case Error::BufferTooSmall: return "buffer too small";
    case Error::Cancelled: return "cancelled";
    case Error::StackTooSmall: return "task stack too small";
    }
    return "?";
}

const char* ContainerName(Container container)
{
    switch (container)
    {
    case Container::Wav: return "WAV";
    case Container::Rifx: return "RIFX";
    case Container::Rf64: return "RF64";
    case Container::Wave64: return "Wave64";
    case Container::Aiff: return "AIFF";
    case Container::Aifc: return "AIFF-C";
    case Container::Flac: return "FLAC";
    case Container::OggFlac: return "Ogg FLAC";
    case Container::Mp3: return "MP3";
    case Container::OggVorbis: return "Ogg Vorbis";
    }
    return "?";
}

const char* CodecName(Codec codec)
{
    switch (codec)
    {
    case Codec::Pcm: return "PCM";
    case Codec::Float: return "float";
    case Codec::ALaw: return "A-law";
    case Codec::MuLaw: return "mu-law";
    case Codec::ImaAdpcm: return "IMA ADPCM";
    case Codec::MsAdpcm: return "MS ADPCM";
    case Codec::AppleIma4: return "IMA4";
    case Codec::Flac: return "FLAC";
    case Codec::Mp3: return "MP3";
    case Codec::Vorbis: return "Vorbis";
    }
    return "?";
}

bool HasDecoder(Codec codec)
{
    switch (codec)
    {
    case Codec::Flac: return CONFIG_CARDENZA_HAL_SAMPLE_FLAC != 0;
    case Codec::Mp3: return CONFIG_CARDENZA_HAL_SAMPLE_MP3 != 0;
    case Codec::Vorbis: return CONFIG_CARDENZA_HAL_SAMPLE_VORBIS != 0;
    default: return true;
    }
}

std::size_t FormatBytes(Format format)
{
    switch (format)
    {
    case Format::U8:
    case Format::S8: return 1;
    case Format::S16: return 2;
    case Format::S24: return 3;
    case Format::S32:
    case Format::F32: return 4;
    case Format::F64: return 8;
    }
    return 0;
}

uint32_t Info::DurationMs() const
{
    if (sampleRate == 0) return 0;
    return static_cast<uint32_t>(static_cast<uint64_t>(frames) * 1000u / sampleRate);
}

float Info::Seconds() const { return sampleRate == 0 ? 0.0f : static_cast<float>(frames) / static_cast<float>(sampleRate); }

Format OutputFormat(const Info& info, const Conversion& conversion)
{
    switch (conversion.type)
    {
    case Type::Int16: return Format::S16;
    case Type::Float32: return Format::F32;
    default: return info.format;
    }
}

uint16_t OutputChannels(const Info& info, const Conversion& conversion)
{
    switch (conversion.channels)
    {
    case Channels::Keep: return info.channels;
    case Channels::Stereo: return 2;
    default: return 1;
    }
}

std::size_t OutputFrameBytes(const Info& info, const Conversion& conversion)
{
    return FormatBytes(OutputFormat(info, conversion)) * OutputChannels(info, conversion);
}

// ---- Sessions ------------------------------------------------------------------------------------------------

namespace Internal {

// One file being read: its bounce block and the work heap.
struct Session {
    Context ctx;
    Heaps* heaps = nullptr;
    uint8_t* bounce = nullptr;
    bool ownBounce = false;

    Error Begin(Source& source, Heaps& h, const Work& work)
    {
        heaps = &h;
        ctx.source = &source;
        ctx.heap.Begin(h, work);
        std::size_t capacity = 0;
        if (source.Data() == nullptr)
        {
            if (work.bounce != nullptr)
            {
                capacity = work.bounceBytes & ~(kSector - 1);
                if (capacity < kMinBounceBytes || reinterpret_cast<uintptr_t>(work.bounce) % 4 != 0) return Error::BadArgument;
                bounce = static_cast<uint8_t*>(work.bounce);
            }
            else
            {
                capacity = std::max(kMinBounceBytes, work.bounceBytes & ~(kSector - 1));
                if (Room(h, Heap::Dma, capacity, work.internalFloor)) bounce = static_cast<uint8_t*>(h.Allocate(Heap::Dma, capacity));
                if (bounce == nullptr && capacity > kMinBounceBytes)
                {
                    capacity = kMinBounceBytes;
                    if (Room(h, Heap::Dma, capacity, work.internalFloor)) bounce = static_cast<uint8_t*>(h.Allocate(Heap::Dma, capacity));
                }
                if (bounce == nullptr) return Error::NoMemory;
                ownBounce = true;
            }
        }
        ctx.bytes.Begin(source, bounce, capacity);
        return Error::None;
    }

    void End()
    {
        if (ownBounce && heaps != nullptr) heaps->Free(bounce);
        bounce = nullptr;
        ownBounce = false;
    }
};

// What an open Stream holds, in its work pool.
struct Decoding {
    Session session;
    Decoder* decoder = nullptr;
    Pool placed = Pool::Any;
    Allocator* allocator = nullptr;
};

struct SampleAccess {
    static void Fill(Sample& sample, void* data, Heaps* heaps, Allocator* allocator, Pool where, Format format, uint16_t channels,
                     uint32_t frames, uint32_t firstFrame, const Info& info)
    {
        sample.data_ = data;
        sample.heaps_ = heaps;
        sample.allocator_ = allocator;
        sample.where_ = where;
        sample.format_ = format;
        sample.channels_ = channels;
        sample.frames_ = frames;
        sample.firstFrame_ = firstFrame;
        sample.info_ = info;
    }
};

}  // namespace Internal

namespace {

bool Lossy(Codec codec) { return codec == Codec::Mp3 || codec == Codec::Vorbis; }

// The file opened, its decoder made, checked against what the caller asked for; closed when it goes.
struct Opened {
    Session session;
    Decoder* decoder = nullptr;
    Info info;

    ~Opened()
    {
        session.ctx.heap.Delete(decoder);
        session.End();
    }

    Error Open(Source& source, Heaps& heaps, const Work& work, bool makeDecoder, uint32_t mp3SeekPoints = 0)
    {
        Error error = RoomOnStack(heaps, kStackDetect);
        if (error == Error::None) error = session.Begin(source, heaps, work);
        if (error != Error::None) return error;
        return OpenAny(session.ctx, info, makeDecoder ? &decoder : nullptr, mp3SeekPoints);
    }
};

Error CheckChannels(const Info& info, Channels channels, uint16_t pick)
{
    return channels == Channels::Pick && pick >= info.channels ? Error::BadArgument : Error::None;
}

// The part of the file asked for: from `first`, `count` frames (0: to the end).
Error Region(const Info& info, uint32_t first, uint32_t asked, uint32_t& count)
{
    if (first >= info.frames) return Error::BadArgument;
    count = info.frames - first;
    if (asked != 0) count = std::min(count, asked);
    return Error::None;
}

}  // namespace

// ---- Sample --------------------------------------------------------------------------------------------------

Sample& Sample::operator=(Sample&& other) noexcept
{
    if (this == &other) return *this;
    Reset();
    data_ = other.data_;
    heaps_ = other.heaps_;
    allocator_ = other.allocator_;
    where_ = other.where_;
    format_ = other.format_;
    channels_ = other.channels_;
    frames_ = other.frames_;
    firstFrame_ = other.firstFrame_;
    info_ = other.info_;
    other.data_ = nullptr;
    other.Reset();
    return *this;
}

void Sample::Reset()
{
    if (data_ != nullptr && where_ != Pool::Buffer && heaps_ != nullptr) FreeBlock(*heaps_, allocator_, where_, data_);
    data_ = nullptr;
    heaps_ = nullptr;
    allocator_ = nullptr;
    where_ = Pool::Any;
    frames_ = 0;
    channels_ = 0;
    firstFrame_ = 0;
    info_ = Info{};
}

void* Sample::Release()
{
    void* data = data_;
    data_ = nullptr;
    Reset();
    return data;
}

// ---- Probe, Load -----------------------------------------------------------------------------------------------

Error Probe(Source& source, Heaps& heaps, Info& info, const ProbeOptions& options)
{
    Opened opened;
    const Error error = opened.Open(source, heaps, options, false);
    info = opened.info;
    return error;
}

Error Load(Source& source, Heaps& heaps, Sample& sample, const LoadOptions& options)
{
    sample.Reset();
    Opened opened;
    Error error = opened.Open(source, heaps, options, true);
    if (error != Error::None) return error;
    const Info& info = opened.info;
    const Conversion& conversion = options.conversion;
    error = RoomOnStack(heaps, opened.decoder->StackNeed());
    if (error == Error::None) error = CheckChannels(info, conversion.channels, conversion.pick);
    if (error != Error::None) return error;
    uint32_t count = 0;
    error = Region(info, options.firstFrame, options.frameCount, count);
    if (error != Error::None) return error;

    const std::size_t frameBytes = OutputFrameBytes(info, conversion);
    const uint64_t total = static_cast<uint64_t>(count) * frameBytes;
    if (total > 0x7FFFFFFFu || total > SIZE_MAX / 2) return Error::TooLong;
    const std::size_t bytes = static_cast<std::size_t>(total);
    void* data = nullptr;
    Pool placed = Pool::Buffer;
    if (options.pool == Pool::Buffer)
    {
        if (options.buffer == nullptr || reinterpret_cast<uintptr_t>(options.buffer) % 4 != 0) return Error::BadArgument;
        if (options.bufferBytes < bytes) return Error::BufferTooSmall;
        data = options.buffer;
    }
    else
    {
        error = AllocateBlock(heaps, options, options.pool, bytes, data, placed);
        if (error != Error::None) return error;
    }

    uint32_t done = 0;
    if (options.firstFrame != 0) error = opened.decoder->Seek(options.firstFrame);
    auto* out = static_cast<uint8_t*>(data);
    while (error == Error::None && done < count)
    {
        Chunk chunk;
        error = opened.decoder->Next(count - done, chunk);
        if (error != Error::None || chunk.frames == 0) break;
        Convert(MakePlan(info, conversion, chunk.format, chunk.bigEndian), chunk.data, chunk.frames, out + static_cast<std::size_t>(done) * frameBytes);
        done += chunk.frames;
    }
    if (error == Error::None && done < count && !Lossy(info.codec)) error = Error::Truncated;
    if (error == Error::None && done == 0) error = Error::NoData;
    if (error != Error::None)
    {
        if (placed != Pool::Buffer) FreeBlock(heaps, options.allocator, placed, data);
        return error;
    }
    SampleAccess::Fill(sample, data, &heaps, options.allocator, placed, OutputFormat(info, conversion), OutputChannels(info, conversion), done,
                       options.firstFrame, info);
    return Error::None;
}

// ---- Stream ----------------------------------------------------------------------------------------------------

Stream::Stream() = default;
Stream::~Stream() { Close(); }

Stream::Stream(Stream&& other) noexcept { *this = static_cast<Stream&&>(other); }

Stream& Stream::operator=(Stream&& other) noexcept
{
    if (this == &other) return *this;
    Close();
    decoding_ = other.decoding_;
    owned_ = std::move(other.owned_);
    info_ = other.info_;
    conversion_ = other.conversion_;
    other.decoding_ = nullptr;
    other.info_ = Info{};
    return *this;
}

void Stream::Close()
{
    if (decoding_ != nullptr)
    {
        Decoding* decoding = decoding_;
        decoding_ = nullptr;
        Heaps& heaps = *decoding->session.heaps;
        const Pool placed = decoding->placed;
        Allocator* allocator = decoding->allocator;
        decoding->session.ctx.heap.Delete(decoding->decoder);
        decoding->session.End();
        decoding->~Decoding();
        FreeBlock(heaps, allocator, placed, decoding);
    }
    owned_.reset();
    info_ = Info{};
}

Error Stream::Open(Source& source, Heaps& heaps, const StreamOptions& options)
{
    Close();
    return OpenOwned(source, heaps, options);
}

Error Stream::Open(std::unique_ptr<Source> source, Heaps& heaps, const StreamOptions& options)
{
    Close();
    if (source == nullptr) return Error::BadArgument;
    Source& file = *source;
    owned_ = std::move(source);
    const Error error = OpenOwned(file, heaps, options);
    if (error != Error::None) owned_.reset();
    return error;
}

Error Stream::OpenOwned(Source& source, Heaps& heaps, const StreamOptions& options)
{
    void* block = nullptr;
    Pool placed = Pool::Any;
    Error error = AllocateBlock(heaps, options, options.workPool, sizeof(Decoding), block, placed);
    if (error != Error::None) return error;
    auto* decoding = new (block) Decoding();
    decoding->placed = placed;
    decoding->allocator = options.allocator;
    decoding_ = decoding;  // Close() takes it apart whatever happens below
    error = RoomOnStack(heaps, kStackDetect);
    if (error == Error::None) error = decoding->session.Begin(source, heaps, options);
    Info info;
    if (error == Error::None) error = OpenAny(decoding->session.ctx, info, &decoding->decoder, options.mp3SeekPoints);
    if (error == Error::None) error = CheckChannels(info, options.conversion.channels, options.conversion.pick);
    if (error != Error::None)
    {
        Close();
        return error;
    }
    info_ = info;
    conversion_ = options.conversion;
    return Error::None;
}

uint32_t Stream::Position() const { return decoding_ != nullptr ? decoding_->decoder->Position() : 0; }

Error Stream::Read(uint32_t frame, void* destination, uint32_t frames, uint32_t& got)
{
    got = 0;
    if (decoding_ == nullptr || (destination == nullptr && frames > 0)) return Error::BadArgument;
    if (frame >= info_.frames || frames == 0) return Error::None;
    Decoder& decoder = *decoding_->decoder;
    Error error = RoomOnStack(*decoding_->session.heaps, decoder.StackNeed());
    if (error == Error::None && decoder.Position() != frame) error = decoder.Seek(frame);
    const std::size_t frameBytes = FrameBytes();
    auto* out = static_cast<uint8_t*>(destination);
    while (error == Error::None && got < frames)
    {
        Chunk chunk;
        error = decoder.Next(frames - got, chunk);
        if (error != Error::None || chunk.frames == 0) break;
        Convert(MakePlan(info_, conversion_, chunk.format, chunk.bigEndian), chunk.data, chunk.frames, out + static_cast<std::size_t>(got) * frameBytes);
        got += chunk.frames;
    }
    return error;
}

Error Stream::ReadNext(void* destination, uint32_t frames, uint32_t& got) { return Read(Position(), destination, frames, got); }

// ---- Transcode -------------------------------------------------------------------------------------------------

void MakeWavHeader(uint8_t* header, uint32_t frames, uint16_t channels, uint32_t sampleRate, const Loop& loop, uint8_t rootNote,
                   int8_t pitchCents)
{
    std::memset(header, 0, kWavHeaderBytes);
    const uint32_t dataBytes = frames * channels * 2u;
    std::memcpy(header, "RIFF", 4);
    PutLe32(header + 4, static_cast<uint32_t>(kWavHeaderBytes - 8) + dataBytes);
    std::memcpy(header + 8, "WAVEfmt ", 8);
    PutLe32(header + 16, 16);
    PutLe16(header + 20, 1);
    PutLe16(header + 22, channels);
    PutLe32(header + 24, sampleRate);
    PutLe32(header + 28, sampleRate * channels * 2u);
    PutLe16(header + 32, channels * 2u);
    PutLe16(header + 34, 16);
    std::size_t at = 36;
    const bool hasLoop = loop.mode != LoopMode::None && loop.end > loop.start;
    if (hasLoop || rootNote != kNoRootNote)
    {
        int note = rootNote != kNoRootNote ? rootNote : 60;
        int cents = pitchCents;
        while (cents < 0 && note > 0)
        {
            --note;
            cents += 100;
        }
        cents = std::clamp(cents, 0, 99);
        const uint32_t size = 36 + (hasLoop ? 24 : 0);
        std::memcpy(header + at, "smpl", 4);
        PutLe32(header + at + 4, size);
        uint8_t* s = header + at + 8;
        PutLe32(s + 8, sampleRate != 0 ? 1000000000u / sampleRate : 0);
        PutLe32(s + 12, static_cast<uint32_t>(note));
        PutLe32(s + 16, static_cast<uint32_t>(((static_cast<uint64_t>(cents) << 32) + 99) / 100));
        PutLe32(s + 28, hasLoop ? 1 : 0);
        if (hasLoop)
        {
            uint8_t* l = s + 36;
            PutLe32(l + 4, loop.mode == LoopMode::Forward ? 0 : (loop.mode == LoopMode::PingPong ? 1 : 2));
            PutLe32(l + 8, loop.start);
            PutLe32(l + 12, loop.end - 1);
            PutLe32(l + 20, loop.playCount);
        }
        at += 8 + size;
    }
    std::memcpy(header + at, "JUNK", 4);
    PutLe32(header + at + 4, static_cast<uint32_t>(kWavHeaderBytes - 8 - at - 8));
    std::memcpy(header + kWavHeaderBytes - 8, "data", 4);
    PutLe32(header + kWavHeaderBytes - 4, dataBytes);
}

Error Transcode(Source& source, Writer& writer, Heaps& heaps, const TranscodeOptions& options, TranscodeResult* result)
{
    if (result != nullptr) *result = TranscodeResult{};
    Opened opened;
    Error error = opened.Open(source, heaps, options, true);
    if (result != nullptr) result->source = opened.info;
    if (error != Error::None) return error;
    const Info& info = opened.info;
    // The card's write path needs what its read path does (kStackDecodePcm).
    error = RoomOnStack(heaps, std::max(opened.decoder->StackNeed(), kStackDecodePcm));
    if (error == Error::None) error = CheckChannels(info, options.channels, options.pick);
    if (error != Error::None) return error;
    uint32_t count = 0;
    error = Region(info, options.firstFrame, options.frameCount, count);
    if (error != Error::None) return error;
    Conversion conversion;
    conversion.type = Type::Int16;
    conversion.channels = options.channels;
    conversion.pick = options.pick;
    const uint16_t channels = OutputChannels(info, conversion);
    const std::size_t frameBytes = OutputFrameBytes(info, conversion);
    if (static_cast<uint64_t>(count) * frameBytes > 0xFFFFFFFFu - kWavHeaderBytes) return Error::TooLong;

    // The block the card writes from: internal, DMA-capable, whole sectors.
    std::size_t capacity = std::max(kMinBounceBytes, options.bounceBytes & ~(kSector - 1));
    uint8_t* block = nullptr;
    if (Room(heaps, Heap::Dma, capacity, options.internalFloor)) block = static_cast<uint8_t*>(heaps.Allocate(Heap::Dma, capacity));
    if (block == nullptr)
    {
        capacity = kMinBounceBytes;
        if (Room(heaps, Heap::Dma, capacity, options.internalFloor)) block = static_cast<uint8_t*>(heaps.Allocate(Heap::Dma, capacity));
    }
    if (block == nullptr) return Error::NoMemory;
    struct Freer {
        Heaps& heaps;
        uint8_t* block;
        ~Freer() { heaps.Free(block); }
    } freer{heaps, block};

    // The header for now (no frames yet), then the samples from byte 512.
    MakeWavHeader(block, 0, channels, info.sampleRate, Loop{}, kNoRootNote, 0);
    if (!writer.Write(0, block, kWavHeaderBytes)) return Error::WriteFailed;
    uint64_t offset = kWavHeaderBytes;
    std::size_t used = 0;
    uint32_t done = 0;
    auto flush = [&]() -> Error {
        if (used == 0) return Error::None;
        if (!writer.Write(offset, block, used)) return Error::WriteFailed;
        offset += used;
        used = 0;
        if (options.progress != nullptr && !options.progress(options.context, done, count)) return Error::Cancelled;
        return Error::None;
    };

    if (options.firstFrame != 0) error = opened.decoder->Seek(options.firstFrame);
    uint8_t straddle[kMaxChannels * 2];
    while (error == Error::None && done < count)
    {
        Chunk chunk;
        error = opened.decoder->Next(count - done, chunk);
        if (error != Error::None || chunk.frames == 0) break;
        const Plan plan = MakePlan(info, conversion, chunk.format, chunk.bigEndian);
        const std::size_t inFrame = FormatBytes(chunk.format) * info.channels;
        uint32_t taken = 0;
        while (taken < chunk.frames && error == Error::None)
        {
            const uint32_t fit = static_cast<uint32_t>((capacity - used) / frameBytes);
            if (fit > 0)
            {
                const uint32_t n = std::min(fit, chunk.frames - taken);
                Convert(plan, chunk.data + taken * inFrame, n, block + used);
                used += n * frameBytes;
                taken += n;
                done += n;
            }
            else
            {
                // A frame across the block's end: half in this block, the rest in the next.
                Convert(plan, chunk.data + taken * inFrame, 1, straddle);
                const std::size_t first = capacity - used;
                std::memcpy(block + used, straddle, first);
                used = capacity;
                ++taken;
                ++done;
                error = flush();
                if (error != Error::None) break;
                std::memcpy(block, straddle + first, frameBytes - first);
                used = frameBytes - first;
                continue;
            }
            if (used == capacity) error = flush();
        }
    }
    if (error == Error::None && done < count && !Lossy(info.codec)) error = Error::Truncated;
    if (error == Error::None && done == 0) error = Error::NoData;
    if (error == Error::None) error = flush();
    if (error != Error::None) return error;

    // The header again, with the frames written and the loop (moved to the part written).
    Loop loop = info.loop;
    if (loop.mode != LoopMode::None)
    {
        const uint64_t first = options.firstFrame;
        if (loop.start >= first && loop.end <= first + done)
        {
            loop.start -= options.firstFrame;
            loop.end -= options.firstFrame;
        }
        else
            loop = Loop{};
    }
    MakeWavHeader(block, done, channels, info.sampleRate, loop, info.rootNote, info.pitchCents);
    if (!writer.Write(0, block, kWavHeaderBytes)) return Error::WriteFailed;
    if (result != nullptr)
    {
        result->frames = done;
        result->channels = channels;
        result->bytes = kWavHeaderBytes + static_cast<uint64_t>(done) * frameBytes;
    }
    return Error::None;
}

}  // namespace CardenzaHAL::Sample

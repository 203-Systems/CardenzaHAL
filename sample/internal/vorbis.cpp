// Ogg Vorbis through stb_vorbis (sample/third_party/stb_vorbis.c, public domain / MIT, unmodified). stb_vorbis reads
// a FILE*, so a file is given to it as one of ours: fopencookie() (glibc, newlib, musl, Emscripten) or funopen() (BSD,
// macOS) over the bounce block, with a small stdio buffer from the work pool. All of its memory is one block of the
// work pool (stb_vorbis_alloc), grown until its setup fits and then cut to what it needs. Exact seeks (a search of the
// pages). A file in memory (MemorySource) is decoded in place. Pure (no ESP-IDF).

#ifndef _GNU_SOURCE
#define _GNU_SOURCE  // fopencookie
#endif

#include <algorithm>
#include <cstdio>

#include "sample/internal/decoding.h"

#if CONFIG_CARDENZA_HAL_SAMPLE_VORBIS
#define STB_VORBIS_HEADER_ONLY
#include "sample/third_party/stb_vorbis.c"

#if defined(__GLIBC__) || defined(__NEWLIB__) || defined(__EMSCRIPTEN__) || defined(__linux__)
#define CARDENZA_SAMPLE_FOPENCOOKIE 1
#elif defined(__APPLE__) || defined(__FreeBSD__) || defined(__NetBSD__) || defined(__OpenBSD__)
#define CARDENZA_SAMPLE_FUNOPEN 1
#endif
#if defined(__has_include)
#if __has_include(<stdio_ext.h>)
#include <stdio_ext.h>
#define CARDENZA_SAMPLE_FSETLOCKING 1
#endif
#endif
#endif

namespace CardenzaHAL::Sample::Internal {

#if CONFIG_CARDENZA_HAL_SAMPLE_VORBIS

namespace {

constexpr uint32_t kBlockFrames = 512;
constexpr std::size_t kFileBuffer = 512;            // stdio's buffer between stb_vorbis's byte reads and ours
// stb_vorbis's memory: tried from here, half as large again each time (doubling took up to twice what a file needs
// for the moment it opens: 256 KB for a 147 KB one), up to the largest.
constexpr std::size_t kFirstSetup = 64 * 1024;
constexpr std::size_t kLargestSetup = 1024 * 1024;
constexpr std::size_t kTrimSlack = 16 * 1024;       // a setup this much larger than needed is made again, smaller

#if CARDENZA_SAMPLE_FOPENCOOKIE
// The cookie functions' types differ between C libraries (ssize_t / _ssize_t, off64_t / off_t / _off64_t): templates
// take whatever cookie_io_functions_t says.
template <class Size, class Char, class Count>
Size CookieRead(void* cookie, Char* buffer, Count bytes)
{
    Bytes& file = static_cast<Context*>(cookie)->bytes;
    const std::size_t got = file.Read(buffer, bytes);
    return got == 0 && file.Failed() ? static_cast<Size>(-1) : static_cast<Size>(got);
}
template <class Offset>
int CookieSeek(void* cookie, Offset* offset, int whence)
{
    Bytes& file = static_cast<Context*>(cookie)->bytes;
    const int from = whence == SEEK_SET ? 0 : (whence == SEEK_CUR ? 1 : 2);
    if (!file.Seek(static_cast<int64_t>(*offset), from)) return -1;
    *offset = static_cast<Offset>(file.Cursor());
    return 0;
}
int CookieClose(void*) { return 0; }

FILE* OpenFile(Context& ctx)
{
    cookie_io_functions_t io{};
    io.read = &CookieRead;
    io.write = nullptr;
    io.seek = &CookieSeek;
    io.close = &CookieClose;
    return fopencookie(&ctx, "r", io);
}
#elif CARDENZA_SAMPLE_FUNOPEN
int FunRead(void* cookie, char* buffer, int bytes)
{
    Bytes& file = static_cast<Context*>(cookie)->bytes;
    const std::size_t got = file.Read(buffer, static_cast<std::size_t>(bytes));
    return got == 0 && file.Failed() ? -1 : static_cast<int>(got);
}
fpos_t FunSeek(void* cookie, fpos_t offset, int whence)
{
    Bytes& file = static_cast<Context*>(cookie)->bytes;
    const int from = whence == SEEK_SET ? 0 : (whence == SEEK_CUR ? 1 : 2);
    return file.Seek(static_cast<int64_t>(offset), from) ? static_cast<fpos_t>(file.Cursor()) : -1;
}
FILE* OpenFile(Context& ctx) { return funopen(&ctx, FunRead, nullptr, FunSeek, nullptr); }
#else
FILE* OpenFile(Context&) { return nullptr; }
#endif

Error FromVorbis(Context& ctx, int error)
{
    if (ctx.bytes.Failed()) return Error::ReadFailed;
    switch (error)
    {
    case VORBIS_outofmem: return Error::NoMemory;
    case VORBIS_unexpected_eof: return Error::Truncated;
    case VORBIS_feature_not_supported:  // floor 0
    case VORBIS_too_many_channels:
    case VORBIS_ogg_skeleton_not_supported: return Error::Unsupported;
    case VORBIS_missing_capture_pattern:
    case VORBIS_invalid_first_page:
    case VORBIS_invalid_stream_structure_version: return Error::BadHeader;
    default: return Error::Corrupt;
    }
}

class VorbisDecoder final : public Decoder {
public:
    std::size_t StackNeed() const override { return kStackDecodeVorbis; }
    VorbisDecoder(Context& ctx, stb_vorbis* vorbis, FILE* file, char* fileBuffer, char* memory, float* block, uint16_t channels, uint32_t frames)
        : ctx_(ctx), vorbis_(vorbis), file_(file), fileBuffer_(fileBuffer), memory_(memory), block_(block), channels_(channels), frames_(frames)
    {
    }
    ~VorbisDecoder() override
    {
        stb_vorbis_close(vorbis_);
        if (file_ != nullptr) fclose(file_);
        ctx_.heap.Free(fileBuffer_);
        ctx_.heap.Free(memory_);
        ctx_.heap.Free(block_);
    }

    Error Next(uint32_t most, Chunk& chunk) override
    {
        chunk.frames = 0;
        if (position_ >= frames_ || most == 0) return Error::None;
        const uint32_t want = std::min({most, kBlockFrames, frames_ - position_});
        const int got = stb_vorbis_get_samples_float_interleaved(vorbis_, channels_, block_, static_cast<int>(want * channels_));
        if (got <= 0)
        {
            if (ctx_.bytes.Failed()) return Error::ReadFailed;
            return Error::None;  // a lossy stream may decode a little less than its last page said
        }
        chunk.data = reinterpret_cast<const uint8_t*>(block_);
        chunk.frames = static_cast<uint32_t>(got);
        chunk.format = Format::F32;
        position_ += chunk.frames;
        return Error::None;
    }

    Error Seek(uint32_t frame) override
    {
        if (!stb_vorbis_seek(vorbis_, frame)) return FromVorbis(ctx_, stb_vorbis_get_error(vorbis_));
        position_ = frame;
        return Error::None;
    }

private:
    Context& ctx_;
    stb_vorbis* vorbis_;
    FILE* file_;
    char* fileBuffer_;
    char* memory_;
    float* block_;
    uint16_t channels_;
    uint32_t frames_;
};

}  // namespace

Error OpenVorbis(Context& ctx, Info& info, Decoder** decoder)
{
    info.container = Container::OggVorbis;
    info.codec = Codec::Vorbis;
    if (const Error error = RoomOnStack(ctx.heap.GetHeaps(), kStackOpenVorbis); error != Error::None) return error;
    const uint8_t* direct = ctx.source != nullptr ? ctx.source->Data() : nullptr;
    if (direct != nullptr && ctx.bytes.Size() > static_cast<uint64_t>(INT32_MAX)) return Error::TooLong;
    FILE* file = nullptr;
    char* fileBuffer = nullptr;
    if (direct == nullptr)
    {
        file = OpenFile(ctx);
        if (file == nullptr) return Error::Unsupported;  // a C library without fopencookie / funopen
#ifdef CARDENZA_SAMPLE_FSETLOCKING
        __fsetlocking(file, FSETLOCKING_BYCALLER);  // one task reads it: no lock per byte
#endif
        fileBuffer = static_cast<char*>(ctx.heap.Allocate(kFileBuffer));
        if (fileBuffer != nullptr) setvbuf(file, fileBuffer, _IOFBF, kFileBuffer);
    }
    char* memory = nullptr;
    stb_vorbis* vorbis = nullptr;
    float* block = nullptr;
    auto fail = [&](Error error) {
        if (vorbis != nullptr) stb_vorbis_close(vorbis);
        if (file != nullptr) fclose(file);
        ctx.heap.Free(fileBuffer);
        ctx.heap.Free(memory);
        ctx.heap.Free(block);
        return error;
    };
    auto open = [&](std::size_t bytes, int& error) -> stb_vorbis* {
        memory = static_cast<char*>(ctx.heap.Allocate(bytes));
        if (memory == nullptr)
        {
            error = VORBIS_outofmem;
            return nullptr;
        }
        stb_vorbis_alloc alloc{memory, static_cast<int>(bytes)};
        stb_vorbis* opened = nullptr;
        if (direct != nullptr) opened = stb_vorbis_open_memory(direct, static_cast<int>(ctx.bytes.Size()), &error, &alloc);
        else
        {
            ctx.bytes.Seek(0, 0);
            fseek(file, 0, SEEK_SET);
            opened = stb_vorbis_open_file(file, 0, &error, &alloc);
        }
        if (opened == nullptr)
        {
            ctx.heap.Free(memory);
            memory = nullptr;
        }
        return opened;
    };

    int error = 0;
    std::size_t size = kFirstSetup;
    for (;;)
    {
        vorbis = open(size, error);
        if (vorbis != nullptr) break;
        if (error != VORBIS_outofmem || size >= kLargestSetup || ctx.heap.OutOfMemory()) return fail(FromVorbis(ctx, error));
        size = std::min(kLargestSetup, (size + size / 2 + 4095) & ~static_cast<std::size_t>(4095));
    }
    const stb_vorbis_info about = stb_vorbis_get_info(vorbis);
    const std::size_t needed = static_cast<std::size_t>(about.setup_memory_required) +
                               static_cast<std::size_t>(std::max(about.setup_temp_memory_required, about.temp_memory_required)) + 64;
    if (needed + kTrimSlack <= size)
    {
        // Made again in what it needs: its memory stays allocated as long as the file is open.
        stb_vorbis_close(vorbis);
        ctx.heap.Free(memory);
        memory = nullptr;
        vorbis = open(needed, error);
        if (vorbis == nullptr) vorbis = open(size, error);
        if (vorbis == nullptr) return fail(FromVorbis(ctx, error));
    }

    info.channels = static_cast<uint16_t>(about.channels);
    info.sampleRate = about.sample_rate;
    info.format = Format::F32;
    info.bits = 0;
    if (info.channels == 0 || info.sampleRate == 0) return fail(Error::BadFormat);
    if (info.sampleRate > kMaxSampleRate) return fail(Error::Unsupported);
    info.blockFrames = static_cast<uint32_t>(about.max_frame_size);
    info.seeking = Seeking::Search;
    const unsigned int frames = stb_vorbis_stream_length_in_samples(vorbis);
    if (ctx.bytes.Failed()) return fail(Error::ReadFailed);
    if (frames == 0) return fail(Error::NoData);
    info.frames = frames;
    ReadOggComments(ctx.bytes, info, false);

    if (decoder == nullptr) return fail(Error::None);
    if (!stb_vorbis_seek_start(vorbis)) return fail(FromVorbis(ctx, stb_vorbis_get_error(vorbis)));
    block = static_cast<float*>(ctx.heap.Allocate(sizeof(float) * kBlockFrames * info.channels));
    if (block == nullptr) return fail(Error::NoMemory);
    *decoder = ctx.heap.New<VorbisDecoder>(ctx, vorbis, file, fileBuffer, memory, block, info.channels, info.frames);
    if (*decoder == nullptr) return fail(Error::NoMemory);
    return Error::None;
}

#else

Error OpenVorbis(Context&, Info& info, Decoder**)
{
    info.container = Container::OggVorbis;
    info.codec = Codec::Vorbis;
    return Error::Unsupported;
}

#endif

}  // namespace CardenzaHAL::Sample::Internal

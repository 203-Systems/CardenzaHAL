// FLAC and Ogg FLAC through dr_flac (sample/third_party/dr_flac.h, public domain / MIT-0, unmodified): read through the
// bounce block (Bytes), its memory from the work pool. Exact seeks (its seek table, else its search of frames).
// Pure (no ESP-IDF).

#include <algorithm>

#include "sample/internal/decoding.h"

#if CONFIG_CARDENZA_HAL_SAMPLE_FLAC
#include "sample/third_party/dr_flac.h"
#endif

namespace CardenzaHAL::Sample::Internal {

#if CONFIG_CARDENZA_HAL_SAMPLE_FLAC

namespace {

constexpr uint32_t kBlockFrames = 512;  // decoded at a time into the decoder's block (work pool)

size_t FlacRead(void* user, void* buffer, size_t bytes) { return static_cast<Context*>(user)->bytes.Read(buffer, bytes); }

drflac_bool32 FlacSeek(void* user, int offset, drflac_seek_origin origin)
{
    const int from = origin == DRFLAC_SEEK_SET ? 0 : (origin == DRFLAC_SEEK_CUR ? 1 : 2);
    return static_cast<Context*>(user)->bytes.Seek(offset, from) ? DRFLAC_TRUE : DRFLAC_FALSE;
}

drflac_bool32 FlacTell(void* user, drflac_int64* cursor)
{
    *cursor = static_cast<drflac_int64>(static_cast<Context*>(user)->bytes.Cursor());
    return DRFLAC_TRUE;
}

void* FlacMalloc(size_t bytes, void* user) { return static_cast<WorkHeap*>(user)->Allocate(bytes); }
void* FlacRealloc(void* block, size_t bytes, void* user) { return static_cast<WorkHeap*>(user)->Reallocate(block, bytes); }
void FlacFree(void* block, void* user) { static_cast<WorkHeap*>(user)->Free(block); }

// Why dr_flac stopped: the card, the end of the file, or the data.
Error Why(Context& ctx)
{
    if (ctx.bytes.Failed()) return Error::ReadFailed;
    if (ctx.heap.OutOfMemory()) return Error::NoMemory;
    if (ctx.bytes.Cursor() >= ctx.bytes.Size()) return Error::Truncated;
    return Error::Corrupt;
}

class FlacDecoder final : public Decoder {
public:
    std::size_t StackNeed() const override { return kStackDecodeFlac; }
    FlacDecoder(Context& ctx, drflac* flac, uint8_t* block, bool wide, uint32_t frames)
        : ctx_(ctx), flac_(flac), block_(block), wide_(wide), frames_(frames)
    {
    }
    ~FlacDecoder() override
    {
        drflac_close(flac_);
        ctx_.heap.Free(block_);
    }

    Error Next(uint32_t most, Chunk& chunk) override
    {
        chunk.frames = 0;
        if (position_ >= frames_ || most == 0) return Error::None;
        const uint32_t want = std::min({most, kBlockFrames, frames_ - position_});
        const drflac_uint64 got = wide_ ? drflac_read_pcm_frames_s32(flac_, want, reinterpret_cast<drflac_int32*>(block_))
                                        : drflac_read_pcm_frames_s16(flac_, want, reinterpret_cast<drflac_int16*>(block_));
        if (got == 0) return Why(ctx_);
        chunk.data = block_;
        chunk.frames = static_cast<uint32_t>(got);
        chunk.format = wide_ ? Format::S32 : Format::S16;
        position_ += chunk.frames;
        return Error::None;
    }

    Error Seek(uint32_t frame) override
    {
        if (!drflac_seek_to_pcm_frame(flac_, frame)) return Why(ctx_);
        position_ = frame;
        return Error::None;
    }

private:
    Context& ctx_;
    drflac* flac_;
    uint8_t* block_;
    bool wide_;
    uint32_t frames_;
};

}  // namespace

Error OpenFlac(Context& ctx, Info& info, Decoder** decoder)
{
    if (info.container != Container::OggFlac) info.container = Container::Flac;
    info.codec = Codec::Flac;
    if (const Error error = RoomOnStack(ctx.heap.GetHeaps(), kStackOpenFlac); error != Error::None) return error;
    drflac_allocation_callbacks callbacks{};
    callbacks.pUserData = &ctx.heap;
    callbacks.onMalloc = FlacMalloc;
    callbacks.onRealloc = FlacRealloc;
    callbacks.onFree = FlacFree;
    ctx.heap.ClearOutOfMemory();
    ctx.bytes.Seek(0, 0);
    drflac* flac = drflac_open(FlacRead, FlacSeek, FlacTell, &ctx, &callbacks);
    if (flac == nullptr)
    {
        const Error why = Why(ctx);
        return why == Error::Corrupt ? Error::BadHeader : why;
    }
    struct Closer {
        drflac* flac;
        ~Closer() { if (flac != nullptr) drflac_close(flac); }
    } closer{flac};

    info.container = flac->container == drflac_container_ogg ? Container::OggFlac : Container::Flac;
    info.codec = Codec::Flac;
    info.channels = flac->channels;
    info.sampleRate = flac->sampleRate;
    info.bits = flac->bitsPerSample;
    if (info.channels == 0 || info.sampleRate == 0 || info.bits == 0) return Error::BadFormat;
    if (info.channels > kMaxChannels || info.sampleRate > kMaxSampleRate || info.bits > 32) return Error::Unsupported;
    info.format = info.bits <= 16 ? Format::S16 : (info.bits <= 24 ? Format::S24 : Format::S32);
    info.seeking = Seeking::Search;
    info.dataOffset = flac->firstFLACFramePosInBytes;
    info.blockFrames = flac->maxBlockSizeInPCMFrames;
    uint64_t frames = flac->totalPCMFrameCount;
    if (frames == 0)
    {
        // A stream that does not say its length: counted by decoding it once.
        frames = drflac_read_pcm_frames_s32(flac, ~static_cast<drflac_uint64>(0), nullptr);
        if (ctx.bytes.Failed()) return Error::ReadFailed;
        if (!drflac_seek_to_pcm_frame(flac, 0)) return Why(ctx);
    }
    if (frames > UINT32_MAX) return Error::TooLong;
    if (frames == 0) return Error::NoData;
    info.frames = static_cast<uint32_t>(frames);

    const uint64_t cursor = ctx.bytes.Cursor();
    if (info.container == Container::Flac) ReadFlacComments(ctx.bytes, info);
    else ReadOggComments(ctx.bytes, info, true);
    ctx.bytes.Seek(static_cast<int64_t>(cursor), 0);

    if (decoder == nullptr) return Error::None;
    const bool wide = info.bits > 16;
    auto* block = static_cast<uint8_t*>(ctx.heap.Allocate(static_cast<std::size_t>(kBlockFrames) * info.channels * (wide ? 4 : 2)));
    if (block == nullptr) return Error::NoMemory;
    *decoder = ctx.heap.New<FlacDecoder>(ctx, flac, block, wide, info.frames);
    if (*decoder == nullptr)
    {
        ctx.heap.Free(block);
        return Error::NoMemory;
    }
    closer.flac = nullptr;
    return Error::None;
}

#else

Error OpenFlac(Context&, Info& info, Decoder**)
{
    if (info.container != Container::OggFlac) info.container = Container::Flac;
    info.codec = Codec::Flac;
    return Error::Unsupported;
}

#endif

}  // namespace CardenzaHAL::Sample::Internal

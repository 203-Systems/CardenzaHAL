// MP3 (MPEG-1 / 2 / 2.5 layers I, II, III) through dr_mp3 (sample/third_party/dr_mp3.h, public domain / MIT-0, with
// minimp3, CC0; unmodified): read through the bounce block (Bytes), its memory from the work pool. Gapless: the
// encoder's delay and padding (LAME's tag) are not frames of the sample. Seeks are exact: with a seek table
// (StreamOptions::mp3SeekPoints) from the point before, without one forwards from where it is or again from the start.
// Pure (no ESP-IDF).

#include <algorithm>

#include "sample/internal/decoding.h"

#if CONFIG_CARDENZA_HAL_SAMPLE_MP3
#include "sample/third_party/dr_mp3.h"
#endif

namespace CardenzaHAL::Sample::Internal {

#if CONFIG_CARDENZA_HAL_SAMPLE_MP3

namespace {

constexpr uint32_t kBlockFrames = 1152;  // one MPEG-1 layer III frame
constexpr uint32_t kMaxSeekPoints = 4096;

size_t Mp3Read(void* user, void* buffer, size_t bytes) { return static_cast<Context*>(user)->bytes.Read(buffer, bytes); }

drmp3_bool32 Mp3Seek(void* user, int offset, drmp3_seek_origin origin)
{
    const int from = origin == DRMP3_SEEK_SET ? 0 : (origin == DRMP3_SEEK_CUR ? 1 : 2);
    return static_cast<Context*>(user)->bytes.Seek(offset, from) ? DRMP3_TRUE : DRMP3_FALSE;
}

drmp3_bool32 Mp3Tell(void* user, drmp3_int64* cursor)
{
    *cursor = static_cast<drmp3_int64>(static_cast<Context*>(user)->bytes.Cursor());
    return DRMP3_TRUE;
}

void* Mp3Malloc(size_t bytes, void* user) { return static_cast<WorkHeap*>(user)->Allocate(bytes); }
void* Mp3Realloc(void* block, size_t bytes, void* user) { return static_cast<WorkHeap*>(user)->Reallocate(block, bytes); }
void Mp3Free(void* block, void* user) { static_cast<WorkHeap*>(user)->Free(block); }

class Mp3Decoder final : public Decoder {
public:
    std::size_t StackNeed() const override { return kStackDecodeMp3; }
    Mp3Decoder(Context& ctx, drmp3* mp3, int16_t* block, drmp3_seek_point* points, uint32_t frames)
        : ctx_(ctx), mp3_(mp3), block_(block), points_(points), frames_(frames)
    {
    }
    ~Mp3Decoder() override
    {
        drmp3_uninit(mp3_);
        ctx_.heap.Free(mp3_);
        ctx_.heap.Free(block_);
        ctx_.heap.Free(points_);
    }

    Error Next(uint32_t most, Chunk& chunk) override
    {
        chunk.frames = 0;
        if (position_ >= frames_ || most == 0) return Error::None;
        const uint32_t want = std::min({most, kBlockFrames, frames_ - position_});
        const drmp3_uint64 got = drmp3_read_pcm_frames_s16(mp3_, want, block_);
        if (got == 0)
        {
            if (ctx_.bytes.Failed()) return Error::ReadFailed;
            if (ctx_.heap.OutOfMemory()) return Error::NoMemory;
            return Error::None;  // a lossy stream may decode a little less than its header said
        }
        chunk.data = reinterpret_cast<const uint8_t*>(block_);
        chunk.frames = static_cast<uint32_t>(got);
        chunk.format = Format::S16;
        position_ += chunk.frames;
        return Error::None;
    }

    Error Seek(uint32_t frame) override
    {
        if (!drmp3_seek_to_pcm_frame(mp3_, frame)) return ctx_.bytes.Failed() ? Error::ReadFailed : Error::Corrupt;
        position_ = frame;
        return Error::None;
    }

private:
    Context& ctx_;
    drmp3* mp3_;
    int16_t* block_;
    drmp3_seek_point* points_;
    uint32_t frames_;
};

}  // namespace

Error OpenMp3(Context& ctx, Info& info, Decoder** decoder, uint32_t seekPoints)
{
    info.container = Container::Mp3;
    info.codec = Codec::Mp3;
    if (const Error error = RoomOnStack(ctx.heap.GetHeaps(), kStackOpenMp3); error != Error::None) return error;
    drmp3_allocation_callbacks callbacks{};
    callbacks.pUserData = &ctx.heap;
    callbacks.onMalloc = Mp3Malloc;
    callbacks.onRealloc = Mp3Realloc;
    callbacks.onFree = Mp3Free;
    ctx.heap.ClearOutOfMemory();
    auto* mp3 = static_cast<drmp3*>(ctx.heap.Allocate(sizeof(drmp3)));
    if (mp3 == nullptr) return Error::NoMemory;
    ctx.bytes.Seek(0, 0);
    if (!drmp3_init(mp3, Mp3Read, Mp3Seek, Mp3Tell, nullptr, &ctx, &callbacks))
    {
        ctx.heap.Free(mp3);
        if (ctx.bytes.Failed()) return Error::ReadFailed;
        return ctx.heap.OutOfMemory() ? Error::NoMemory : Error::Corrupt;
    }
    int16_t* block = nullptr;
    drmp3_seek_point* points = nullptr;
    auto fail = [&](Error error) {
        drmp3_uninit(mp3);
        ctx.heap.Free(mp3);
        ctx.heap.Free(block);
        ctx.heap.Free(points);
        return error;
    };

    info.channels = static_cast<uint16_t>(mp3->channels);
    info.sampleRate = mp3->sampleRate;
    info.format = Format::S16;
    info.bits = 0;
    if (info.channels == 0 || info.sampleRate == 0) return fail(Error::BadFormat);
    info.dataOffset = mp3->streamStartOffset;
    info.blockFrames = info.sampleRate >= 32000 ? 1152 : 576;
    // Its length: the Xing / Info header's (less LAME's delay and padding), else every frame header counted.
    const drmp3_uint64 frames = drmp3_get_pcm_frame_count(mp3);
    if (ctx.bytes.Failed()) return fail(Error::ReadFailed);
    if (frames > UINT32_MAX) return fail(Error::TooLong);
    if (frames == 0) return fail(Error::NoData);
    info.frames = static_cast<uint32_t>(frames);
    info.seeking = Seeking::FromStart;

    if (decoder == nullptr)
    {
        fail(Error::None);
        return Error::None;
    }
    if (seekPoints > 0)
    {
        drmp3_uint32 count = std::min(seekPoints, kMaxSeekPoints);
        points = static_cast<drmp3_seek_point*>(ctx.heap.Allocate(sizeof(drmp3_seek_point) * count));
        if (points == nullptr) return fail(Error::NoMemory);
        if (!drmp3_calculate_seek_points(mp3, &count, points)) return fail(ctx.bytes.Failed() ? Error::ReadFailed : Error::Corrupt);
        if (count > 0 && drmp3_bind_seek_table(mp3, count, points)) info.seeking = Seeking::Search;
    }
    block = static_cast<int16_t*>(ctx.heap.Allocate(sizeof(int16_t) * kBlockFrames * info.channels));
    if (block == nullptr) return fail(Error::NoMemory);
    *decoder = ctx.heap.New<Mp3Decoder>(ctx, mp3, block, points, info.frames);
    if (*decoder == nullptr) return fail(Error::NoMemory);
    return Error::None;
}

#else

Error OpenMp3(Context&, Info& info, Decoder**, uint32_t)
{
    info.container = Container::Mp3;
    info.codec = Codec::Mp3;
    return Error::Unsupported;
}

#endif

}  // namespace CardenzaHAL::Sample::Internal

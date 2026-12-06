// WAV and its kin (RIFX, RF64 / BW64, Wave64) and AIFF / AIFF-C: the containers and the codecs they carry that
// this library decodes itself (PCM, float, A-law, mu-law, IMA ADPCM, MS ADPCM, Apple IMA4). Pure (no ESP-IDF).
//
// Strict and bounded: a header is read a chunk at a time through the bounce block, every size is checked against
// the file before it is used, a container may have at most kMaxChunks chunks, the samples must all be in the file
// (Truncated), and a decoder's blocks come from the work pool with its floor. What may be lenient is: a RIFF size
// larger than the file (the file's end counts), bytes after the last chunk, a missing pad byte at the end, broken
// optional chunks (smpl, inst, cue, MARK, INST: ignored).

#include <algorithm>
#include <cstring>

#include "sample/internal/decoding.h"

namespace CardenzaHAL::Sample::Internal {

namespace {

// Wave64's chunk GUIDs: the RIFF code, then these 12 bytes (its "riff" GUID is its own).
constexpr uint8_t kW64Tail[12] = {0xF3, 0xAC, 0xD3, 0x11, 0x8C, 0xD1, 0x00, 0xC0, 0x4F, 0x8E, 0xDB, 0x8A};
constexpr uint8_t kW64Riff[16] = {'r', 'i', 'f', 'f', 0x2E, 0x91, 0xCF, 0x11, 0xA5, 0xD6, 0x28, 0xDB, 0x04, 0xC1, 0x00, 0x00};
// WAVE_FORMAT_EXTENSIBLE's SubFormat: the format tag (2 bytes), then these 14.
constexpr uint8_t kSubFormatTail[14] = {0x00, 0x00, 0x00, 0x00, 0x10, 0x00, 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71};

constexpr uint16_t kTagPcm = 0x0001;
constexpr uint16_t kTagMsAdpcm = 0x0002;
constexpr uint16_t kTagFloat = 0x0003;
constexpr uint16_t kTagALaw = 0x0006;
constexpr uint16_t kTagMuLaw = 0x0007;
constexpr uint16_t kTagImaAdpcm = 0x0011;
constexpr uint16_t kTagExtensible = 0xFFFE;

constexpr uint8_t kMaxMsCoefficients = 32;
constexpr int16_t kMsStandardCoefficients[7][2] = {{256, 0}, {512, -256}, {0, 0}, {192, 64}, {240, 0}, {460, -208}, {392, -232}};
constexpr int16_t kMsAdaptation[16] = {230, 230, 230, 230, 307, 409, 512, 614, 768, 614, 512, 409, 307, 230, 230, 230};
constexpr int16_t kImaSteps[89] = {
    7,     8,     9,     10,    11,    12,    13,    14,    16,    17,    19,    21,    23,    25,    28,    31,
    34,    37,    41,    45,    50,    55,    60,    66,    73,    80,    88,    97,    107,   118,   130,   143,
    157,   173,   190,   209,   230,   253,   279,   307,   337,   371,   408,   449,   494,   544,   598,   658,
    724,   796,   876,   963,   1060,  1166,  1282,  1411,  1552,  1707,  1878,  2066,  2272,  2499,  2749,  3024,
    3327,  3660,  4026,  4428,  4871,  5358,  5894,  6484,  7132,  7845,  8630,  9493,  10442, 11487, 12635, 13899,
    15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767};
constexpr int8_t kImaIndex[16] = {-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8};

// What the container says of its samples.
struct Layout {
    Codec codec = Codec::Pcm;
    Format stored = Format::S16;  // PCM and float: a sample in the file
    bool bigEndian = false;
    uint16_t channels = 0;
    uint32_t blockBytes = 0;
    uint32_t blockFrames = 1;
    uint64_t dataOffset = 0;
    uint64_t dataBytes = 0;
    uint32_t frames = 0;
    uint8_t coefficientCount = 0;
    int16_t coefficients[kMaxMsCoefficients][2] = {};
};

int16_t Clamp16(int32_t value) { return static_cast<int16_t>(value < -32768 ? -32768 : (value > 32767 ? 32767 : value)); }

int16_t MuLaw(uint8_t code)
{
    code = static_cast<uint8_t>(~code);
    int t = ((code & 0x0F) << 3) + 0x84;
    t <<= (code & 0x70) >> 4;
    return static_cast<int16_t>((code & 0x80) ? (0x84 - t) : (t - 0x84));
}

int16_t ALaw(uint8_t code)
{
    code ^= 0x55;
    int t = (code & 0x0F) << 4;
    const int segment = (code & 0x70) >> 4;
    if (segment == 0) t += 8;
    else
    {
        t += 0x108;
        if (segment > 1) t <<= segment - 1;
    }
    return static_cast<int16_t>((code & 0x80) ? t : -t);
}

// IMA ADPCM's nibble the reference way (the step's shifts summed), as WAV's and QuickTime's decoders do it.
struct ImaState {
    int32_t predictor = 0;
    int32_t index = 0;
};
int16_t ImaExpand(ImaState& state, unsigned nibble)
{
    const int32_t step = kImaSteps[state.index];
    int32_t diff = step >> 3;
    if (nibble & 4) diff += step;
    if (nibble & 2) diff += step >> 1;
    if (nibble & 1) diff += step >> 2;
    state.predictor = Clamp16((nibble & 8) ? state.predictor - diff : state.predictor + diff);
    state.index = std::clamp<int32_t>(state.index + kImaIndex[nibble & 15], 0, 88);
    return static_cast<int16_t>(state.predictor);
}

struct MsState {
    int32_t sample1 = 0;
    int32_t sample2 = 0;
    int32_t delta = 0;
    int32_t c1 = 0;
    int32_t c2 = 0;
};
int16_t MsExpand(MsState& state, unsigned nibble)
{
    int64_t predictor = (static_cast<int64_t>(state.sample1) * state.c1 + static_cast<int64_t>(state.sample2) * state.c2) / 256;
    const int32_t signedNibble = (nibble & 8) ? static_cast<int32_t>(nibble) - 16 : static_cast<int32_t>(nibble);
    predictor += static_cast<int64_t>(signedNibble) * state.delta;
    const int16_t sample = static_cast<int16_t>(predictor < -32768 ? -32768 : (predictor > 32767 ? 32767 : predictor));
    state.sample2 = state.sample1;
    state.sample1 = sample;
    int64_t delta = (static_cast<int64_t>(kMsAdaptation[nibble & 15]) * state.delta) >> 8;
    if (delta < 16) delta = 16;
    if (delta > INT32_MAX / 768) delta = INT32_MAX / 768;
    state.delta = static_cast<int32_t>(delta);
    return sample;
}

// 80-bit IEEE extended (AIFF's sample rate) as whole hertz; 0 when it is not a rate.
uint32_t ExtendedRate(const uint8_t* p)
{
    if (p[0] & 0x80) return 0;  // negative
    const int exponent = ((p[0] & 0x7F) << 8) | p[1];
    uint64_t mantissa = 0;
    for (int i = 0; i < 8; ++i) mantissa = (mantissa << 8) | p[2 + i];
    if (mantissa == 0) return 0;
    const int shift = 16383 + 63 - exponent;
    if (shift <= 0 || shift >= 64) return shift <= 0 ? kMaxSampleRate + 1 : 0;
    const uint64_t rate = mantissa >> shift;
    return rate > kMaxSampleRate ? kMaxSampleRate + 1 : static_cast<uint32_t>(rate);
}

Format PcmFormat(unsigned containerBytes, bool aiff)
{
    switch (containerBytes)
    {
    case 1: return aiff ? Format::S8 : Format::U8;
    case 2: return Format::S16;
    case 3: return Format::S24;
    default: return Format::S32;
    }
}

// ---- Decoders ------------------------------------------------------------------------------------------------

// PCM and float: the file's own bytes, in place in the bounce block (or the source's memory).
class PcmDecoder final : public Decoder {
public:
    std::size_t StackNeed() const override { return kStackDecodePcm; }
    PcmDecoder(Context& ctx, const Layout& layout) : ctx_(ctx), layout_(layout) {}

    Error Next(uint32_t most, Chunk& chunk) override
    {
        chunk.frames = 0;
        if (position_ >= layout_.frames || most == 0) return Error::None;
        const uint64_t offset = layout_.dataOffset + static_cast<uint64_t>(position_) * layout_.blockBytes;
        const uint8_t* data = nullptr;
        std::size_t available = 0;
        const Error error = ctx_.bytes.Peek(offset, layout_.blockBytes, data, available);
        if (error != Error::None) return error;
        const uint64_t whole = available / layout_.blockBytes;
        if (whole == 0) return ctx_.bytes.Failed() ? Error::ReadFailed : Error::Truncated;
        const uint32_t frames = static_cast<uint32_t>(std::min<uint64_t>({whole, most, layout_.frames - position_}));
        chunk.data = data;
        chunk.frames = frames;
        chunk.format = layout_.stored;
        chunk.bigEndian = layout_.bigEndian;
        position_ += frames;
        return Error::None;
    }

    Error Seek(uint32_t frame) override
    {
        position_ = frame;
        return Error::None;
    }

private:
    Context& ctx_;
    Layout layout_;
};

// A-law and mu-law: a byte a sample, decoded into a block of int16.
class LawDecoder final : public Decoder {
public:
    std::size_t StackNeed() const override { return kStackDecodePcm; }
    static constexpr uint32_t kSamples = 2048;

    LawDecoder(Context& ctx, const Layout& layout, int16_t* samples) : ctx_(ctx), layout_(layout), samples_(samples) {}
    ~LawDecoder() override { ctx_.heap.Free(samples_); }

    Error Next(uint32_t most, Chunk& chunk) override
    {
        chunk.frames = 0;
        if (position_ >= layout_.frames || most == 0) return Error::None;
        const uint64_t offset = layout_.dataOffset + static_cast<uint64_t>(position_) * layout_.blockBytes;
        const uint8_t* data = nullptr;
        std::size_t available = 0;
        const Error error = ctx_.bytes.Peek(offset, layout_.blockBytes, data, available);
        if (error != Error::None) return error;
        const uint64_t whole = available / layout_.blockBytes;
        if (whole == 0) return ctx_.bytes.Failed() ? Error::ReadFailed : Error::Truncated;
        const uint32_t frames = static_cast<uint32_t>(
            std::min<uint64_t>({whole, most, layout_.frames - position_, kSamples / layout_.channels}));
        const uint32_t count = frames * layout_.channels;
        if (layout_.codec == Codec::ALaw)
            for (uint32_t i = 0; i < count; ++i) samples_[i] = ALaw(data[i]);
        else
            for (uint32_t i = 0; i < count; ++i) samples_[i] = MuLaw(data[i]);
        chunk.data = reinterpret_cast<const uint8_t*>(samples_);
        chunk.frames = frames;
        chunk.format = Format::S16;
        position_ += frames;
        return Error::None;
    }

    Error Seek(uint32_t frame) override
    {
        position_ = frame;
        return Error::None;
    }

private:
    Context& ctx_;
    Layout layout_;
    int16_t* samples_;
};

// IMA ADPCM, MS ADPCM and Apple IMA4: a block at a time, from the block's own header (Apple IMA4 carries its
// predictor over from the block before when it was the one decoded last, as QuickTime and FFmpeg do).
class AdpcmDecoder final : public Decoder {
public:
    std::size_t StackNeed() const override { return kStackDecodeAdpcm; }
    AdpcmDecoder(Context& ctx, const Layout& layout, uint8_t* block, int16_t* samples)
        : ctx_(ctx), layout_(layout), block_(block), samples_(samples)
    {
    }
    ~AdpcmDecoder() override
    {
        ctx_.heap.Free(block_);
        ctx_.heap.Free(samples_);
        ctx_.heap.Free(checkpoints_);
    }

    Error Next(uint32_t most, Chunk& chunk) override
    {
        chunk.frames = 0;
        if (position_ >= layout_.frames || most == 0) return Error::None;
        const uint32_t blockIndex = position_ / layout_.blockFrames;
        const uint32_t within = position_ % layout_.blockFrames;
        if (!decoded_ || decodedBlock_ != blockIndex)
        {
            const Error error = DecodeBlock(blockIndex);
            if (error != Error::None) return error;
        }
        if (within >= validFrames_) return Error::Truncated;
        const uint32_t frames = std::min({most, validFrames_ - within, layout_.frames - position_});
        chunk.data = reinterpret_cast<const uint8_t*>(samples_ + static_cast<std::size_t>(within) * layout_.channels);
        chunk.frames = frames;
        chunk.format = Format::S16;
        position_ += frames;
        return Error::None;
    }

    Error Seek(uint32_t frame) override
    {
        position_ = frame;
        return Error::None;
    }

private:
    // Apple's IMA4 keeps a packet's whole predictor from the end of the packet before (its header has only the top
    // nine bits), so a packet decodes exactly only after the ones before it. A seek decodes from the nearest packet
    // whose state is known: one passed before (a checkpoint, every 16 packets at first, at most kCheckpoints of them,
    // thinned out to every 32, 64... packets as the file is passed), the packet decoded last, or the first packet.
    Error DecodeBlock(uint32_t blockIndex)
    {
        const bool follows = decoded_ && decodedBlock_ + 1 == blockIndex;
        if (layout_.codec != Codec::AppleIma4 || blockIndex == 0 || follows) return ReadAndDecode(blockIndex, follows);
        if (checkpoints_ == nullptr && !noCheckpoints_)
        {
            checkpoints_ = static_cast<uint32_t*>(ctx_.heap.Allocate(sizeof(uint32_t) * kCheckpoints * (1u + layout_.channels)));
            noCheckpoints_ = checkpoints_ == nullptr;
            ctx_.heap.ClearOutOfMemory();  // slower without them, as exact
        }
        uint32_t from = 0;  // the next packet to decode; ima_ holds the state entering it when `carried`
        bool carried = false;
        if (decoded_ && decodedBlock_ < blockIndex)
        {
            from = decodedBlock_ + 1;
            carried = true;
        }
        for (uint32_t i = checkpointCount_; i-- > 0;)
        {
            const uint32_t* entry = checkpoints_ + static_cast<std::size_t>(i) * (1u + layout_.channels);
            if (entry[0] > blockIndex) continue;
            if (!carried || entry[0] > from)
            {
                from = entry[0];
                carried = true;
                for (uint32_t c = 0; c < layout_.channels; ++c)
                {
                    ima_[c].predictor = static_cast<int16_t>(entry[1 + c] & 0xFFFF);
                    ima_[c].index = static_cast<int32_t>(entry[1 + c] >> 16);
                }
            }
            break;
        }
        for (uint32_t packet = from; packet < blockIndex; ++packet)
        {
            const Error error = ReadAndDecode(packet, carried || packet > from);
            if (error != Error::None) return error;
        }
        return ReadAndDecode(blockIndex, true);
    }

    void Remember(uint32_t next)
    {
        if (checkpoints_ == nullptr || next % stride_ != 0) return;
        const std::size_t width = 1u + layout_.channels;
        if (checkpointCount_ > 0 && checkpoints_[(checkpointCount_ - 1) * width] >= next) return;
        if (checkpointCount_ == kCheckpoints)
        {
            // Full: every other one goes, and from now on one every twice as many packets.
            stride_ *= 2;
            uint32_t kept = 0;
            for (uint32_t i = 0; i < checkpointCount_; ++i)
                if (checkpoints_[i * width] % stride_ == 0)
                    std::memmove(checkpoints_ + kept++ * width, checkpoints_ + i * width, width * sizeof(uint32_t));
            checkpointCount_ = kept;
            if (next % stride_ != 0) return;
        }
        uint32_t* entry = checkpoints_ + checkpointCount_++ * width;
        entry[0] = next;
        for (uint32_t c = 0; c < layout_.channels; ++c)
            entry[1 + c] = (static_cast<uint32_t>(ima_[c].predictor) & 0xFFFF) | (static_cast<uint32_t>(ima_[c].index) << 16);
    }

    Error ReadAndDecode(uint32_t blockIndex, bool follows)
    {
        const uint64_t start = static_cast<uint64_t>(blockIndex) * layout_.blockBytes;
        if (start >= layout_.dataBytes) return Error::Truncated;
        const uint32_t bytes = static_cast<uint32_t>(std::min<uint64_t>(layout_.blockBytes, layout_.dataBytes - start));
        const Error error = ctx_.bytes.ReadExact(layout_.dataOffset + start, block_, bytes);
        if (error != Error::None) return error == Error::Truncated && ctx_.bytes.Failed() ? Error::ReadFailed : error;
        decoded_ = false;
        Error result = Error::None;
        switch (layout_.codec)
        {
        case Codec::ImaAdpcm: result = DecodeIma(bytes); break;
        case Codec::MsAdpcm: result = DecodeMs(bytes); break;
        default: result = DecodeIma4(bytes, follows); break;
        }
        if (result != Error::None) return result;
        decoded_ = true;
        decodedBlock_ = blockIndex;
        if (layout_.codec == Codec::AppleIma4) Remember(blockIndex + 1);
        return Error::None;
    }

    Error DecodeIma(uint32_t bytes)
    {
        const uint32_t channels = layout_.channels;
        if (bytes < 4 * channels) return Error::Truncated;
        for (uint32_t c = 0; c < channels; ++c)
        {
            const uint8_t* header = block_ + 4 * c;
            ima_[c].predictor = static_cast<int16_t>(Le16(header));
            if (header[2] > 88) return Error::Corrupt;
            ima_[c].index = header[2];
            samples_[c] = static_cast<int16_t>(ima_[c].predictor);
        }
        const uint32_t groups = (bytes - 4 * channels) / (4 * channels);
        uint32_t frames = 1 + groups * 8;
        if (frames > layout_.blockFrames) frames = layout_.blockFrames;
        for (uint32_t g = 0; g < groups; ++g)
            for (uint32_t c = 0; c < channels; ++c)
            {
                const uint8_t* word = block_ + 4 * channels + (static_cast<std::size_t>(g) * channels + c) * 4;
                for (uint32_t k = 0; k < 8; ++k)
                {
                    const uint32_t frame = 1 + g * 8 + k;
                    const unsigned nibble = (k & 1) ? (word[k >> 1] >> 4) : (word[k >> 1] & 0x0F);
                    const int16_t sample = ImaExpand(ima_[c], nibble);
                    if (frame < frames) samples_[static_cast<std::size_t>(frame) * channels + c] = sample;
                }
            }
        validFrames_ = frames;
        return Error::None;
    }

    Error DecodeMs(uint32_t bytes)
    {
        const uint32_t channels = layout_.channels;
        if (bytes < 7 * channels) return Error::Truncated;
        MsState state[kMaxChannels];
        for (uint32_t c = 0; c < channels; ++c)
        {
            const uint8_t predictor = block_[c];
            if (predictor >= layout_.coefficientCount) return Error::Corrupt;
            state[c].c1 = layout_.coefficients[predictor][0];
            state[c].c2 = layout_.coefficients[predictor][1];
            state[c].delta = static_cast<int16_t>(Le16(block_ + channels + 2 * c));
            state[c].sample1 = static_cast<int16_t>(Le16(block_ + 3 * channels + 2 * c));
            state[c].sample2 = static_cast<int16_t>(Le16(block_ + 5 * channels + 2 * c));
            samples_[c] = static_cast<int16_t>(state[c].sample2);
            samples_[channels + c] = static_cast<int16_t>(state[c].sample1);
        }
        const uint64_t nibbles = static_cast<uint64_t>(bytes - 7 * channels) * 2;
        uint64_t frames = 2 + nibbles / channels;
        if (frames > layout_.blockFrames) frames = layout_.blockFrames;
        const uint8_t* data = block_ + 7 * channels;
        const uint64_t used = (frames - 2) * channels;
        for (uint64_t k = 0; k < used; ++k)
        {
            const uint8_t byte = data[k >> 1];
            const unsigned nibble = (k & 1) ? (byte & 0x0F) : (byte >> 4);
            const uint32_t channel = static_cast<uint32_t>(k % channels);
            samples_[2 * channels + k] = MsExpand(state[channel], nibble);
        }
        validFrames_ = static_cast<uint32_t>(frames);
        return Error::None;
    }

    Error DecodeIma4(uint32_t bytes, bool follows)
    {
        const uint32_t channels = layout_.channels;
        if (bytes < 34 * channels) return Error::Truncated;
        for (uint32_t c = 0; c < channels; ++c)
        {
            const uint8_t* packet = block_ + 34 * c;
            const int32_t header = static_cast<int16_t>(Be16(packet));
            const int32_t index = header & 0x7F;
            const int32_t predictor = header & ~0x7F;
            if (index > 88) return Error::Corrupt;
            // QuickTime keeps the full predictor of the packet before when this one's 9 bits agree with it.
            const int32_t difference = predictor > ima_[c].predictor ? predictor - ima_[c].predictor : ima_[c].predictor - predictor;
            if (!(follows && ima_[c].index == index && difference <= 0x7F))
            {
                ima_[c].index = index;
                ima_[c].predictor = predictor;
            }
            for (uint32_t i = 0; i < 32; ++i)
            {
                const uint8_t byte = packet[2 + i];
                samples_[static_cast<std::size_t>(2 * i) * channels + c] = ImaExpand(ima_[c], byte & 0x0F);
                samples_[static_cast<std::size_t>(2 * i + 1) * channels + c] = ImaExpand(ima_[c], byte >> 4);
            }
        }
        validFrames_ = 64;
        return Error::None;
    }

    Context& ctx_;
    Layout layout_;
    uint8_t* block_;
    int16_t* samples_;
    ImaState ima_[kMaxChannels];
    bool decoded_ = false;
    uint32_t decodedBlock_ = 0;
    uint32_t validFrames_ = 0;
    static constexpr uint32_t kCheckpoints = 64;
    uint32_t* checkpoints_ = nullptr;  // IMA4: [packet, channel states...] each, the packets in order
    uint32_t checkpointCount_ = 0;
    uint32_t stride_ = 16;
    bool noCheckpoints_ = false;
};

Error MakeDecoder(Context& ctx, const Layout& layout, Decoder** decoder)
{
    if (decoder == nullptr) return Error::None;
    *decoder = nullptr;
    switch (layout.codec)
    {
    case Codec::Pcm:
    case Codec::Float:
        *decoder = ctx.heap.New<PcmDecoder>(ctx, layout);
        break;
    case Codec::ALaw:
    case Codec::MuLaw:
    {
        auto* samples = static_cast<int16_t*>(ctx.heap.Allocate(LawDecoder::kSamples * sizeof(int16_t)));
        if (samples == nullptr) return Error::NoMemory;
        *decoder = ctx.heap.New<LawDecoder>(ctx, layout, samples);
        if (*decoder == nullptr) ctx.heap.Free(samples);
        break;
    }
    default:
    {
        auto* block = static_cast<uint8_t*>(ctx.heap.Allocate(layout.blockBytes));
        auto* samples = static_cast<int16_t*>(ctx.heap.Allocate(static_cast<std::size_t>(layout.blockFrames) * layout.channels * sizeof(int16_t)));
        if (block != nullptr && samples != nullptr) *decoder = ctx.heap.New<AdpcmDecoder>(ctx, layout, block, samples);
        if (*decoder == nullptr)
        {
            ctx.heap.Free(block);
            ctx.heap.Free(samples);
        }
        break;
    }
    }
    return *decoder != nullptr ? Error::None : Error::NoMemory;
}

void FillInfo(Info& info, const Layout& layout)
{
    info.codec = layout.codec;
    info.channels = layout.channels;
    info.frames = layout.frames;
    info.dataOffset = layout.dataOffset;
    info.dataBytes = layout.dataBytes;
    info.blockBytes = layout.blockBytes;
    info.blockFrames = layout.blockFrames;
    // Apple's IMA4 carries the predictor from packet to packet (below): a seek decodes from a state it knows.
    info.seeking = layout.codec == Codec::AppleIma4 ? Seeking::Search : Seeking::Instant;
    info.bigEndian = layout.bigEndian && (layout.codec == Codec::Pcm || layout.codec == Codec::Float);
    info.format = (layout.codec == Codec::Pcm || layout.codec == Codec::Float) ? layout.stored : Format::S16;
    if (info.loop.mode != LoopMode::None && !(info.loop.start < info.loop.end && info.loop.end <= info.frames))
        info.loop = Loop{};
    uint8_t kept = 0;
    for (uint8_t i = 0; i < info.markerCount; ++i)
        if (info.markers[i].frame <= info.frames) info.markers[kept++] = info.markers[i];
    info.markerCount = kept;
}

// ---- WAV, RIFX, RF64, BW64, Wave64 ---------------------------------------------------------------------------

// A field of a RIFX file is big-endian, of the others little-endian.
struct Fields {
    bool big = false;
    uint16_t U16(const uint8_t* p) const { return big ? Be16(p) : Le16(p); }
    uint32_t U32(const uint8_t* p) const { return big ? Be32(p) : Le32(p); }
};

Error ParseFmt(const uint8_t* p, uint64_t size, const Fields& f, Layout& layout, Info& info)
{
    if (size < 16) return Error::BadHeader;
    uint16_t tag = f.U16(p);
    const uint16_t channels = f.U16(p + 2);
    const uint32_t rate = f.U32(p + 4);
    const uint16_t blockAlign = f.U16(p + 12);
    const uint16_t bits = f.U16(p + 14);
    const uint16_t extra = size >= 18 ? f.U16(p + 16) : 0;
    uint16_t validBits = bits;
    if (tag == kTagExtensible)
    {
        if (size < 40 || extra < 22) return Error::BadHeader;
        validBits = f.U16(p + 18);
        info.channelMask = f.U32(p + 20);
        if (std::memcmp(p + 26, kSubFormatTail, sizeof(kSubFormatTail)) != 0) return Error::Unsupported;
        tag = Le16(p + 24);  // a GUID: little-endian in either file
        if (validBits == 0) validBits = bits;
        if (validBits > bits) return Error::BadFormat;
    }
    if (channels == 0 || rate == 0 || blockAlign == 0) return Error::BadFormat;
    if (channels > kMaxChannels || rate > kMaxSampleRate) return Error::Unsupported;
    info.sampleRate = rate;
    layout.channels = channels;
    layout.blockBytes = blockAlign;
    layout.blockFrames = 1;
    switch (tag)
    {
    case kTagPcm:
    {
        if (bits == 0) return Error::BadFormat;
        if (bits > 32) return Error::Unsupported;
        const unsigned container = (bits + 7u) / 8u;
        if (blockAlign != channels * container) return Error::BadFormat;
        layout.codec = Codec::Pcm;
        layout.stored = PcmFormat(container, false);
        info.bits = validBits;
        return Error::None;
    }
    case kTagFloat:
        if (bits != 32 && bits != 64) return Error::BadFormat;
        if (blockAlign != channels * (bits / 8u)) return Error::BadFormat;
        layout.codec = Codec::Float;
        layout.stored = bits == 32 ? Format::F32 : Format::F64;
        info.bits = bits;
        return Error::None;
    case kTagALaw:
    case kTagMuLaw:
        if (bits != 8 || blockAlign != channels) return Error::BadFormat;
        layout.codec = tag == kTagALaw ? Codec::ALaw : Codec::MuLaw;
        info.bits = 8;
        return Error::None;
    case kTagImaAdpcm:
    {
        if (bits != 4) return bits == 3 ? Error::Unsupported : Error::BadFormat;
        const uint32_t header = 4u * channels;
        if (blockAlign <= header || (blockAlign - header) % header != 0) return Error::BadFormat;
        const uint32_t most = 1 + (blockAlign - header) / header * 8;
        const uint16_t given = (size >= 20 && extra >= 2) ? f.U16(p + 18) : 0;
        if (given > most) return Error::BadFormat;
        layout.codec = Codec::ImaAdpcm;
        layout.blockFrames = given != 0 ? given : most;
        info.bits = 4;
        return Error::None;
    }
    case kTagMsAdpcm:
    {
        if (bits != 4) return Error::BadFormat;
        const uint32_t header = 7u * channels;
        if (blockAlign <= header) return Error::BadFormat;
        const uint32_t most = 2 + (blockAlign - header) * 2 / channels;
        uint16_t given = 0;
        layout.codec = Codec::MsAdpcm;
        if (size >= 22 && extra >= 4)
        {
            given = f.U16(p + 18);
            const uint16_t count = f.U16(p + 20);
            if (count < 7) return Error::BadFormat;
            if (count > kMaxMsCoefficients || 22u + 4u * count > size) return count > kMaxMsCoefficients ? Error::Unsupported : Error::BadHeader;
            layout.coefficientCount = static_cast<uint8_t>(count);
            for (uint16_t i = 0; i < count; ++i)
            {
                layout.coefficients[i][0] = static_cast<int16_t>(f.U16(p + 22 + 4 * i));
                layout.coefficients[i][1] = static_cast<int16_t>(f.U16(p + 24 + 4 * i));
            }
        }
        else
        {
            layout.coefficientCount = 7;
            std::memcpy(layout.coefficients, kMsStandardCoefficients, sizeof(kMsStandardCoefficients));
        }
        if (given > most) return Error::BadFormat;
        layout.blockFrames = given != 0 ? given : most;
        if (layout.blockFrames < 2) return Error::BadFormat;
        info.bits = 4;
        return Error::None;
    }
    default:
        return Error::Unsupported;  // MP3 or ADPCM of other kinds in a WAV, GSM, ...
    }
}

void ParseSmpl(const uint8_t* p, uint64_t size, const Fields& f, Info& info)
{
    if (size < 36) return;
    const uint32_t unity = f.U32(p + 12);
    const uint32_t fraction = f.U32(p + 16);
    const uint32_t loops = f.U32(p + 28);
    if (unity <= 127)
    {
        info.rootNote = static_cast<uint8_t>(unity);
        info.pitchCents = static_cast<int8_t>((static_cast<uint64_t>(fraction) * 100) >> 32);
    }
    const uint64_t fit = (size - 36) / 24;
    const uint64_t count = std::min<uint64_t>(loops, fit);
    info.loopCount = static_cast<uint8_t>(std::min<uint64_t>(count, 255));
    if (count == 0) return;
    const uint8_t* loop = p + 36;
    const uint32_t type = f.U32(loop + 4);
    const uint32_t start = f.U32(loop + 8);
    const uint32_t end = f.U32(loop + 12);
    if (type > 2 || end == UINT32_MAX) return;
    info.loop.mode = type == 0 ? LoopMode::Forward : (type == 1 ? LoopMode::PingPong : LoopMode::Backward);
    info.loop.start = start;
    info.loop.end = end + 1;  // smpl's end is the loop's last frame
    info.loop.playCount = f.U32(loop + 20);
}

Error ParseWave(Context& ctx, Info& info, Layout& layout, Container container, const Fields& fields)
{
    Bytes& bytes = ctx.bytes;
    const uint64_t fileSize = bytes.Size();
    const uint8_t* p = nullptr;
    std::size_t available = 0;
    const bool w64 = container == Container::Wave64;
    const unsigned headerBytes = w64 ? 24 : 8;
    uint64_t formEnd = 0;
    uint64_t offset = w64 ? 40 : 12;
    uint64_t ds64Data = UINT64_MAX;

    Error error = bytes.Peek(0, 40, p, available);
    if (error != Error::None) return error;
    if (w64)
    {
        if (available < 40) return Error::Truncated;
        formEnd = Le64(p + 16);
    }
    else
    {
        const uint32_t riffSize = fields.U32(p + 4);
        formEnd = 8 + static_cast<uint64_t>(riffSize);
        if (container == Container::Rf64)
        {
            // RF64 / BW64: ds64 comes first with the 64-bit sizes.
            if (available < 12 + 8 + 24) return Error::Truncated;
            if (!Tag(p + 12, "ds64") || Le32(p + 16) < 24) return Error::BadHeader;
            const uint8_t* ds64 = p + 20;
            if (riffSize == UINT32_MAX) formEnd = 8 + Le64(ds64);
            ds64Data = Le64(ds64 + 8);
        }
    }
    const uint64_t limit = std::min(formEnd, fileSize);

    bool haveFormat = false;
    bool haveData = false;
    uint64_t factFrames = UINT64_MAX;
    bool haveSmpl = false;
    for (unsigned count = 0;; ++count)
    {
        if (offset + headerBytes > limit) break;
        if (count >= kMaxChunks) return Error::BadHeader;
        error = bytes.Peek(offset, headerBytes, p, available);
        if (error != Error::None) return error;
        if (available < headerBytes) return Error::Truncated;
        char id[4] = {'?', '?', '?', '?'};
        uint64_t size = 0;
        if (w64)
        {
            if (std::memcmp(p + 4, kW64Tail, sizeof(kW64Tail)) == 0) std::memcpy(id, p, 4);
            const uint64_t total = Le64(p + 16);
            if (total < 24) return Error::BadHeader;
            size = total - 24;
        }
        else
        {
            std::memcpy(id, p, 4);
            size = fields.U32(p + 4);
        }
        const auto is = [&id](const char* tag) { return std::memcmp(id, tag, 4) == 0; };
        if (container == Container::Rf64 && is("data") && size == UINT32_MAX) size = ds64Data;
        const uint64_t body = offset + headerBytes;
        if (size > fileSize) size = fileSize + 1;  // keeps the sums below from wrapping; checked against the file next
        const uint64_t end = body + size;
        const uint64_t next = w64 ? (end + 7) / 8 * 8 : end + (size & 1);
        if (is("data"))
        {
            if (haveData) return Error::BadHeader;
            if (end > fileSize) return Error::Truncated;
            haveData = true;
            layout.dataOffset = body;
            layout.dataBytes = size;
        }
        else if (end > limit)
        {
            if (haveFormat && haveData) break;  // something cut off after the samples
            return Error::Truncated;
        }
        else if (is("fmt "))
        {
            if (haveFormat) return Error::BadHeader;
            const std::size_t want = static_cast<std::size_t>(std::min<uint64_t>(size, 22 + 4 * kMaxMsCoefficients));
            error = bytes.Peek(body, want, p, available);
            if (error != Error::None) return error;
            if (available < want) return Error::Truncated;
            error = ParseFmt(p, size, fields, layout, info);
            if (error != Error::None) return error;
            haveFormat = true;
        }
        else if (is("fact") && size >= 4)
        {
            if (bytes.Peek(body, 4, p, available) == Error::None && available >= 4) factFrames = fields.U32(p);
        }
        else if (is("smpl") && !haveSmpl)
        {
            const std::size_t want = static_cast<std::size_t>(std::min<uint64_t>(size, 36 + 24));
            if (bytes.Peek(body, want, p, available) == Error::None && available >= want)
            {
                const uint8_t rootBefore = info.rootNote;
                const int8_t centsBefore = info.pitchCents;
                ParseSmpl(p, size, fields, info);
                if (info.rootNote == kNoRootNote)
                {
                    info.rootNote = rootBefore;
                    info.pitchCents = centsBefore;
                }
                haveSmpl = true;
            }
        }
        else if (is("inst") && size >= 7 && !haveSmpl)
        {
            if (bytes.Peek(body, 7, p, available) == Error::None && available >= 7 && p[0] <= 127)
            {
                info.rootNote = p[0];
                info.pitchCents = static_cast<int8_t>(-static_cast<int8_t>(p[1]));
            }
        }
        else if (is("cue ") && size >= 4 && info.markerCount == 0)
        {
            if (bytes.Peek(body, 4, p, available) == Error::None && available >= 4)
            {
                const uint64_t points = std::min<uint64_t>({fields.U32(p), (size - 4) / 24, kMaxMarkers});
                for (uint64_t i = 0; i < points; ++i)
                {
                    if (bytes.Peek(body + 4 + 24 * i, 24, p, available) != Error::None || available < 24) break;
                    info.markers[info.markerCount++] = Marker{fields.U32(p), fields.U32(p + 20)};
                }
            }
        }
        if (next <= offset) return Error::BadHeader;
        offset = next;
    }
    if (!haveFormat) return Error::BadHeader;
    if (!haveData) return Error::NoData;

    // Frames: whole frames, or whole blocks and the part of a block at the end (`fact` trims its padding).
    uint64_t frames = 0;
    if (layout.codec == Codec::ImaAdpcm || layout.codec == Codec::MsAdpcm)
    {
        const uint64_t blocks = layout.dataBytes / layout.blockBytes;
        const uint64_t rest = layout.dataBytes % layout.blockBytes;
        frames = blocks * layout.blockFrames;
        const uint32_t channels = layout.channels;
        if (layout.codec == Codec::ImaAdpcm && rest >= 4u * channels)
            frames += std::min<uint64_t>(layout.blockFrames, 1 + (rest - 4u * channels) / (4u * channels) * 8);
        else if (layout.codec == Codec::MsAdpcm && rest >= 7u * channels)
            frames += std::min<uint64_t>(layout.blockFrames, 2 + (rest - 7u * channels) * 2 / channels);
        if (factFrames < frames) frames = factFrames;
    }
    else
        frames = layout.dataBytes / layout.blockBytes;
    if (frames > UINT32_MAX) return Error::TooLong;
    if (frames == 0) return Error::NoData;
    layout.frames = static_cast<uint32_t>(frames);
    layout.bigEndian = fields.big;
    info.container = container;
    return Error::None;
}

// ---- AIFF, AIFF-C ---------------------------------------------------------------------------------------------

Error AifcCodec(const uint8_t* type, uint16_t bits, Layout& layout, Info& info)
{
    const unsigned container = (bits + 7u) / 8u;
    layout.codec = Codec::Pcm;
    if (Tag(type, "NONE") || Tag(type, "twos") || Tag(type, "sowt"))
    {
        if (bits == 0) return Error::BadFormat;
        if (bits > 32) return Error::Unsupported;
        layout.stored = PcmFormat(container, true);
        layout.bigEndian = !Tag(type, "sowt");
        info.bits = bits;
    }
    else if (Tag(type, "in24") || Tag(type, "23ni"))
    {
        layout.stored = Format::S24;
        layout.bigEndian = Tag(type, "in24");
        info.bits = 24;
    }
    else if (Tag(type, "in32") || Tag(type, "42ni"))
    {
        layout.stored = Format::S32;
        layout.bigEndian = Tag(type, "in32");
        info.bits = 32;
    }
    else if (Tag(type, "fl32") || Tag(type, "FL32") || Tag(type, "fl64") || Tag(type, "FL64"))
    {
        layout.codec = Codec::Float;
        layout.stored = (type[2] == '3') ? Format::F32 : Format::F64;
        layout.bigEndian = true;
        info.bits = type[2] == '3' ? 32 : 64;
    }
    else if (Tag(type, "raw "))
    {
        if (bits != 8) return Error::Unsupported;
        layout.stored = Format::U8;
        info.bits = 8;
    }
    else if (Tag(type, "ulaw") || Tag(type, "ULAW") || Tag(type, "alaw") || Tag(type, "ALAW"))
    {
        layout.codec = (type[0] == 'a' || type[0] == 'A') ? Codec::ALaw : Codec::MuLaw;
        info.bits = 8;
    }
    else if (Tag(type, "ima4"))
    {
        layout.codec = Codec::AppleIma4;
        info.bits = 4;
    }
    else
        return Error::Unsupported;  // MACE, QDesign, GSM, ...
    return Error::None;
}

Error ParseAiff(Context& ctx, Info& info, Layout& layout, bool aifc)
{
    Bytes& bytes = ctx.bytes;
    const uint64_t fileSize = bytes.Size();
    const uint8_t* p = nullptr;
    std::size_t available = 0;
    Error error = bytes.Peek(0, 12, p, available);
    if (error != Error::None) return error;
    const uint64_t limit = std::min<uint64_t>(8 + static_cast<uint64_t>(Be32(p + 4)), fileSize);

    bool haveComm = false;
    bool haveSound = false;
    uint32_t frames = 0;
    uint16_t bits = 0;
    uint8_t type[4] = {'N', 'O', 'N', 'E'};
    uint64_t soundStart = 0;
    uint64_t soundEnd = 0;
    uint64_t markStart = 0;
    uint64_t markSize = 0;
    int16_t loopMode = 0;
    int16_t loopBegin = 0;
    int16_t loopEnd = 0;
    uint64_t offset = 12;
    for (unsigned count = 0;; ++count)
    {
        if (offset + 8 > limit) break;
        if (count >= kMaxChunks) return Error::BadHeader;
        error = bytes.Peek(offset, 8, p, available);
        if (error != Error::None) return error;
        if (available < 8) return Error::Truncated;
        char id[4];
        std::memcpy(id, p, 4);
        const uint64_t size = Be32(p + 4);
        const uint64_t body = offset + 8;
        const uint64_t end = body + size;
        const auto is = [&id](const char* tag) { return std::memcmp(id, tag, 4) == 0; };
        if (is("SSND"))
        {
            if (haveSound) return Error::BadHeader;
            if (size < 8) return Error::BadHeader;
            error = bytes.Peek(body, 8, p, available);
            if (error != Error::None) return error;
            if (available < 8) return Error::Truncated;
            const uint64_t skip = Be32(p);
            if (8 + skip > size) return Error::BadHeader;
            soundStart = body + 8 + skip;
            soundEnd = std::min(end, fileSize);
            haveSound = true;
        }
        else if (end > limit)
        {
            if (haveComm && haveSound) break;
            return Error::Truncated;
        }
        else if (is("COMM"))
        {
            if (haveComm || size < (aifc ? 22u : 18u)) return Error::BadHeader;
            error = bytes.Peek(body, 22, p, available);
            if (error != Error::None) return error;
            if (available < (aifc ? 22u : 18u)) return Error::Truncated;
            const int16_t channels = static_cast<int16_t>(Be16(p));
            frames = Be32(p + 2);
            const int16_t sampleBits = static_cast<int16_t>(Be16(p + 6));
            const uint32_t rate = ExtendedRate(p + 8);
            if (channels <= 0 || sampleBits <= 0 || rate == 0) return Error::BadFormat;
            if (channels > kMaxChannels || rate > kMaxSampleRate) return Error::Unsupported;
            layout.channels = static_cast<uint16_t>(channels);
            bits = static_cast<uint16_t>(sampleBits);
            info.sampleRate = rate;
            if (aifc) std::memcpy(type, p + 18, 4);
            haveComm = true;
        }
        else if (is("INST") && size >= 20)
        {
            if (bytes.Peek(body, 20, p, available) == Error::None && available >= 20)
            {
                if (static_cast<int8_t>(p[0]) >= 0)
                {
                    info.rootNote = p[0];
                    info.pitchCents = static_cast<int8_t>(-std::clamp<int>(static_cast<int8_t>(p[1]), -50, 50));
                }
                loopMode = static_cast<int16_t>(Be16(p + 8));
                loopBegin = static_cast<int16_t>(Be16(p + 10));
                loopEnd = static_cast<int16_t>(Be16(p + 12));
            }
        }
        else if (is("MARK") && size >= 2)
        {
            markStart = body;
            markSize = size;
        }
        if (end + (size & 1) <= offset) return Error::BadHeader;
        offset = end + (size & 1);
    }
    if (!haveComm) return Error::BadHeader;
    if (!haveSound) return Error::NoData;
    error = aifc ? AifcCodec(type, bits, layout, info) : AifcCodec(reinterpret_cast<const uint8_t*>("NONE"), bits, layout, info);
    if (error != Error::None) return error;

    const uint32_t channels = layout.channels;
    uint64_t needed = 0;
    switch (layout.codec)
    {
    case Codec::AppleIma4:
        // COMM counts packets of 64 frames each.
        layout.blockBytes = 34 * channels;
        layout.blockFrames = 64;
        needed = static_cast<uint64_t>(frames) * layout.blockBytes;
        if (static_cast<uint64_t>(frames) * 64 > UINT32_MAX) return Error::TooLong;
        frames *= 64;
        break;
    case Codec::ALaw:
    case Codec::MuLaw:
        layout.blockBytes = channels;
        needed = static_cast<uint64_t>(frames) * layout.blockBytes;
        break;
    default:
        layout.blockBytes = channels * static_cast<uint32_t>(FormatBytes(layout.stored));
        needed = static_cast<uint64_t>(frames) * layout.blockBytes;
        break;
    }
    if (frames == 0) return Error::NoData;
    if (soundStart > soundEnd || needed > soundEnd - soundStart) return Error::Truncated;
    layout.dataOffset = soundStart;
    layout.dataBytes = needed;
    layout.frames = frames;
    info.container = aifc ? Container::Aifc : Container::Aiff;

    // MARK: markers, and the INST sustain loop's two of them. Read in pieces; at most 1024 looked at.
    if (markSize >= 2 && bytes.Peek(markStart, 2, p, available) == Error::None && available >= 2)
    {
        const unsigned count = std::min<unsigned>(Be16(p), 1024);
        uint64_t at = markStart + 2;
        const uint64_t markEnd = markStart + markSize;
        int64_t begin = -1;
        int64_t finish = -1;
        for (unsigned i = 0; i < count && at + 7 <= markEnd; ++i)
        {
            if (bytes.Peek(at, 7, p, available) != Error::None || available < 7) break;
            const int16_t id = static_cast<int16_t>(Be16(p));
            const uint32_t position = Be32(p + 2);
            const unsigned nameBytes = 1u + p[6];
            at += 6 + nameBytes + (nameBytes & 1);
            if (info.markerCount < kMaxMarkers) info.markers[info.markerCount++] = Marker{static_cast<uint32_t>(static_cast<uint16_t>(id)), position};
            if (loopMode != 0 && id == loopBegin) begin = position;
            if (loopMode != 0 && id == loopEnd) finish = position;
        }
        if ((loopMode == 1 || loopMode == 2) && begin >= 0 && finish >= 0)
        {
            info.loop.mode = loopMode == 1 ? LoopMode::Forward : LoopMode::PingPong;
            info.loop.start = static_cast<uint32_t>(begin);
            info.loop.end = static_cast<uint32_t>(finish);
            info.loopCount = 1;
        }
    }
    return Error::None;
}

}  // namespace

Error OpenRiff(Context& ctx, Info& info, Decoder** decoder)
{
    if (const Error error = RoomOnStack(ctx.heap.GetHeaps(), kStackOpenRiff); error != Error::None) return error;
    const uint8_t* p = nullptr;
    std::size_t available = 0;
    Error error = ctx.bytes.Peek(0, 40, p, available);
    if (error != Error::None) return error;
    if (available < 12) return available >= 4 && (Tag(p, "RIFF") || Tag(p, "RIFX") || Tag(p, "FORM")) ? Error::Truncated : Error::NotAudio;
    Layout layout;
    Fields fields;
    if (Tag(p + 8, "WAVE") && (Tag(p, "RIFF") || Tag(p, "RIFX") || Tag(p, "RF64") || Tag(p, "BW64")))
    {
        fields.big = Tag(p, "RIFX");
        const Container container = Tag(p, "RIFF") ? Container::Wav : (fields.big ? Container::Rifx : Container::Rf64);
        error = ParseWave(ctx, info, layout, container, fields);
    }
    else if (available >= 40 && std::memcmp(p, kW64Riff, 16) == 0 && Tag(p + 24, "wave") && std::memcmp(p + 28, kW64Tail, 12) == 0)
        error = ParseWave(ctx, info, layout, Container::Wave64, fields);
    else if (Tag(p, "FORM") && (Tag(p + 8, "AIFF") || Tag(p + 8, "AIFC")))
        error = ParseAiff(ctx, info, layout, Tag(p + 8, "AIFC"));
    else
        return Error::NotAudio;
    if (error != Error::None) return error;
    FillInfo(info, layout);
    return MakeDecoder(ctx, layout, decoder);
}

}  // namespace CardenzaHAL::Sample::Internal

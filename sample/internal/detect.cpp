// Which format a file is, from its first bytes. Pure (no ESP-IDF).

#include <cstring>

#include "sample/internal/decoding.h"

namespace CardenzaHAL::Sample::Internal {

namespace {

// An MPEG audio frame header: its frame's size in bytes (0: not a header; 1: free format, size unknown).
uint32_t Mp3FrameBytes(const uint8_t* h)
{
    if (h[0] != 0xFF || (h[1] & 0xE0) != 0xE0) return 0;
    const unsigned version = (h[1] >> 3) & 3;  // 0 MPEG 2.5, 1 reserved, 2 MPEG 2, 3 MPEG 1
    const unsigned layer = (h[1] >> 1) & 3;    // 1 III, 2 II, 3 I
    const unsigned bitrateIndex = h[2] >> 4;
    const unsigned rateIndex = (h[2] >> 2) & 3;
    if (version == 1 || layer == 0 || bitrateIndex == 15 || rateIndex == 3) return 0;
    if (bitrateIndex == 0) return 1;
    static constexpr uint16_t kBitrates[5][15] = {
        {0, 32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384, 416, 448},  // MPEG 1 layer I
        {0, 32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384},     // MPEG 1 layer II
        {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320},      // MPEG 1 layer III
        {0, 32, 48, 56, 64, 80, 96, 112, 128, 144, 160, 176, 192, 224, 256},     // MPEG 2 / 2.5 layer I
        {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160},          // MPEG 2 / 2.5 layers II, III
    };
    static constexpr uint32_t kRates[3] = {44100, 48000, 32000};
    const bool mpeg1 = version == 3;
    const unsigned table = mpeg1 ? (3 - layer) : (layer == 3 ? 3 : 4);
    const uint32_t bitrate = kBitrates[table][bitrateIndex] * 1000u;
    const uint32_t rate = kRates[rateIndex] >> (mpeg1 ? 0 : (version == 2 ? 1 : 2));
    const uint32_t padding = (h[2] >> 1) & 1;
    if (layer == 3) return (12 * bitrate / rate + padding) * 4;
    const uint32_t slots = (layer == 1 && !mpeg1) ? 72 : 144;
    return slots * bitrate / rate + padding;
}

bool SameStream(const uint8_t* a, const uint8_t* b) { return (a[1] & 0xFE) == (b[1] & 0xFE) && ((a[2] >> 2) & 3) == ((b[2] >> 2) & 3); }

// An MP3 frame at `offset`, and (when the file has room for it) the next one of the same stream right after it.
bool Mp3At(Bytes& bytes, uint64_t offset)
{
    const uint8_t* p = nullptr;
    std::size_t available = 0;
    if (bytes.Peek(offset, 4, p, available) != Error::None || available < 4) return false;
    uint8_t first[4];
    std::memcpy(first, p, 4);
    const uint32_t frame = Mp3FrameBytes(first);
    if (frame == 0) return false;
    if (frame == 1 || offset + frame + 4 > bytes.Size()) return true;
    if (bytes.Peek(offset + frame, 4, p, available) != Error::None || available < 4) return false;
    return Mp3FrameBytes(p) != 0 && SameStream(first, p);
}

}  // namespace

Error OpenAny(Context& ctx, Info& info, Decoder** decoder, uint32_t mp3SeekPoints)
{
    info = Info{};
    if (decoder != nullptr) *decoder = nullptr;
    Bytes& bytes = ctx.bytes;
    const uint8_t* p = nullptr;
    std::size_t available = 0;
    Error error = bytes.Peek(0, 64, p, available);
    if (error != Error::None) return error;
    if (available < 4) return Error::NotAudio;
    if (Tag(p, "RIFF") || Tag(p, "RIFX") || Tag(p, "RF64") || Tag(p, "BW64") || Tag(p, "FORM") || Tag(p, "riff"))
        return OpenRiff(ctx, info, decoder);
    if (Tag(p, "fLaC")) return OpenFlac(ctx, info, decoder);
    if (Tag(p, "OggS"))
    {
        // The first packet of the first page says what the stream is.
        if (available < 28) return Error::Truncated;
        const uint64_t packet = 27u + p[26];
        uint8_t head[8] = {};
        error = bytes.ReadExact(packet, head, sizeof(head));
        if (error != Error::None) return error;
        if (head[0] == 0x7F && std::memcmp(head + 1, "FLAC", 4) == 0)
        {
            info.container = Container::OggFlac;
            return OpenFlac(ctx, info, decoder);
        }
        if (head[0] == 0x01 && std::memcmp(head + 1, "vorbis", 6) == 0) return OpenVorbis(ctx, info, decoder);
        return Error::Unsupported;  // Opus, Speex, Theora, ...
    }
    // ID3v2 tags (MP3's, now and then a FLAC's), then what follows them.
    uint64_t offset = 0;
    for (int tags = 0; tags < 8; ++tags)
    {
        uint8_t id3[10];
        if (offset + 10 > bytes.Size() || bytes.ReadExact(offset, id3, sizeof(id3)) != Error::None) break;
        if (!(id3[0] == 'I' && id3[1] == 'D' && id3[2] == '3')) break;
        if ((id3[6] | id3[7] | id3[8] | id3[9]) & 0x80) return Error::BadHeader;
        const uint64_t size = (static_cast<uint64_t>(id3[6]) << 21) | (id3[7] << 14) | (id3[8] << 7) | id3[9];
        offset += 10 + size + ((id3[5] & 0x10) ? 10 : 0);
        if (offset > bytes.Size()) return Error::Truncated;
    }
    if (offset > 0)
    {
        uint8_t next[4] = {};
        if (offset + 4 <= bytes.Size() && bytes.ReadExact(offset, next, 4) == Error::None && Tag(next, "fLaC"))
            return OpenFlac(ctx, info, decoder);
        if (offset >= bytes.Size()) return Error::NoData;
    }
    if (Mp3At(bytes, offset)) return OpenMp3(ctx, info, decoder, mp3SeekPoints);
    // After a tag some files have padding or junk before their first frame: the next 4 KB are looked at.
    if (offset > 0)
        for (uint64_t at = offset + 1; at < offset + 4096 && at + 4 <= bytes.Size(); ++at)
        {
            if (bytes.Peek(at, 1, p, available) != Error::None || available == 0) break;
            if (p[0] == 0xFF && Mp3At(bytes, at)) return OpenMp3(ctx, info, decoder, mp3SeekPoints);
        }
    return Error::NotAudio;
}

}  // namespace CardenzaHAL::Sample::Internal

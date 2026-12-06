// Loop points from Vorbis comments: LOOPSTART with LOOPLENGTH or LOOPEND, in frames (RPG Maker's way, read by game
// engines and trackers), in a native FLAC's VORBIS_COMMENT block or the comment packet of an Ogg FLAC or Ogg Vorbis
// stream. Read in place through the bounce block: only comments of 64 bytes or fewer are copied, so a picture in the
// comments costs a skip, not memory. Pure (no ESP-IDF).

#include <algorithm>
#include <cstring>

#include "sample/internal/decoding.h"

namespace CardenzaHAL::Sample::Internal {

namespace {

constexpr std::size_t kLongestComment = 64;
constexpr uint32_t kMostComments = 1024;
constexpr unsigned kMostPages = 4096;

struct LoopComments {
    uint32_t start = UINT32_MAX;
    uint32_t length = UINT32_MAX;
    uint32_t end = UINT32_MAX;
};

bool EqualsNoCase(const char* text, std::size_t bytes, const char* name)
{
    const std::size_t length = std::strlen(name);
    if (bytes != length) return false;
    for (std::size_t i = 0; i < length; ++i)
    {
        char c = text[i];
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
        if (c != name[i]) return false;
    }
    return true;
}

void Apply(const char* text, std::size_t bytes, LoopComments& loop)
{
    const char* equals = static_cast<const char*>(std::memchr(text, '=', bytes));
    if (equals == nullptr) return;
    const std::size_t nameBytes = static_cast<std::size_t>(equals - text);
    uint32_t* target = nullptr;
    if (EqualsNoCase(text, nameBytes, "LOOPSTART")) target = &loop.start;
    else if (EqualsNoCase(text, nameBytes, "LOOPLENGTH")) target = &loop.length;
    else if (EqualsNoCase(text, nameBytes, "LOOPEND")) target = &loop.end;
    else return;
    uint64_t value = 0;
    const char* c = equals + 1;
    const char* end = text + bytes;
    if (c == end) return;
    for (; c < end; ++c)
    {
        if (*c < '0' || *c > '9') return;
        value = value * 10 + static_cast<unsigned>(*c - '0');
        if (value >= UINT32_MAX) return;
    }
    *target = static_cast<uint32_t>(value);
}

void Finish(Info& info, const LoopComments& loop)
{
    if (loop.start == UINT32_MAX) return;
    uint64_t end = info.frames;
    if (loop.length != UINT32_MAX) end = static_cast<uint64_t>(loop.start) + loop.length;
    else if (loop.end != UINT32_MAX) end = loop.end;
    if (!(loop.start < end && end <= info.frames)) return;
    info.loop.mode = LoopMode::Forward;
    info.loop.start = loop.start;
    info.loop.end = static_cast<uint32_t>(end);
    info.loop.playCount = 0;
    info.loopCount = 1;
}

// A range of the file, read in order.
class Range {
public:
    Range(Bytes& bytes, uint64_t at, uint64_t end) : bytes_(bytes), at_(at), end_(end) {}
    bool Read(void* destination, std::size_t n)
    {
        if (n > end_ - at_ || bytes_.ReadExact(at_, destination, n) != Error::None) return false;
        at_ += n;
        return true;
    }
    bool Skip(uint64_t n)
    {
        if (n > end_ - at_) return false;
        at_ += n;
        return true;
    }

private:
    Bytes& bytes_;
    uint64_t at_;
    uint64_t end_;
};

// One packet of the file's first Ogg stream, read in order across its segments and pages.
class OggPacket {
public:
    explicit OggPacket(Bytes& bytes) : bytes_(bytes) {}

    // The start of packet `index` (0 is the first) of the stream the file's first page belongs to.
    bool Start(unsigned index)
    {
        if (!LoadPage()) return false;
        for (unsigned packet = 0; packet < index;)
        {
            const bool ends = lacing_[segment_] < 255;
            if (!NextSegment()) return false;
            if (ends) ++packet;
        }
        return true;
    }

    bool Read(void* destination, std::size_t n)
    {
        auto* out = static_cast<uint8_t*>(destination);
        while (n > 0)
        {
            if (!Ready()) return false;
            const std::size_t k = std::min<std::size_t>(n, left_);
            if (bytes_.ReadExact(at_, out, k) != Error::None) return false;
            at_ += k;
            left_ -= static_cast<unsigned>(k);
            out += k;
            n -= k;
        }
        return true;
    }

    bool Skip(uint64_t n)
    {
        while (n > 0)
        {
            if (!Ready()) return false;
            const uint64_t k = std::min<uint64_t>(n, left_);
            at_ += k;
            left_ -= static_cast<unsigned>(k);
            n -= k;
        }
        return true;
    }

private:
    // Bytes left in the packet's current segment, moving to its next segment when this one is done.
    bool Ready()
    {
        while (left_ == 0)
        {
            if (lacing_[segment_] < 255) return false;  // the packet ends here
            if (!NextSegment()) return false;
        }
        return true;
    }

    bool NextSegment()
    {
        at_ += left_;
        if (++segment_ >= segments_) return LoadPage();
        left_ = lacing_[segment_];
        return true;
    }

    bool LoadPage()
    {
        for (;;)
        {
            if (++pages_ > kMostPages) return false;
            uint8_t header[27];
            if (bytes_.ReadExact(nextPage_, header, sizeof(header)) != Error::None) return false;
            if (!Tag(header, "OggS") || header[4] != 0) return false;
            const uint32_t serial = Le32(header + 14);
            const unsigned segments = header[26];
            if (segments > 0 && bytes_.ReadExact(nextPage_ + 27, lacing_, segments) != Error::None) return false;
            const uint64_t data = nextPage_ + 27 + segments;
            uint64_t total = 0;
            for (unsigned i = 0; i < segments; ++i) total += lacing_[i];
            nextPage_ = data + total;
            if (!started_)
            {
                serial_ = serial;
                started_ = true;
            }
            else if (serial != serial_)
                continue;
            if (segments == 0) continue;
            segments_ = segments;
            segment_ = 0;
            at_ = data;
            left_ = lacing_[0];
            return true;
        }
    }

    Bytes& bytes_;
    uint64_t nextPage_ = 0;
    uint64_t at_ = 0;
    uint32_t serial_ = 0;
    bool started_ = false;
    unsigned pages_ = 0;
    unsigned segments_ = 0;
    unsigned segment_ = 0;
    unsigned left_ = 0;
    uint8_t lacing_[255] = {};
};

// The comment list (after its packet's or block's own header): vendor, count, comments.
template <class Reader>
void ParseComments(Reader& reader, LoopComments& loop)
{
    uint8_t word[4];
    if (!reader.Read(word, 4) || !reader.Skip(Le32(word)) || !reader.Read(word, 4)) return;
    const uint32_t count = std::min(Le32(word), kMostComments);
    for (uint32_t i = 0; i < count; ++i)
    {
        if (!reader.Read(word, 4)) return;
        const uint32_t length = Le32(word);
        if (length <= kLongestComment)
        {
            char text[kLongestComment];
            if (!reader.Read(text, length)) return;
            Apply(text, length, loop);
        }
        else if (!reader.Skip(length))
            return;
    }
}

}  // namespace

void ReadFlacComments(Bytes& bytes, Info& info)
{
    LoopComments loop;
    uint64_t offset = 0;
    for (int tags = 0; tags < 8; ++tags)  // ID3 tags in front, as dr_flac skips them
    {
        uint8_t id3[10];
        if (bytes.ReadExact(offset, id3, sizeof(id3)) != Error::None || !(id3[0] == 'I' && id3[1] == 'D' && id3[2] == '3')) break;
        offset += 10 +
                  ((static_cast<uint64_t>(id3[6] & 0x7F) << 21) | ((id3[7] & 0x7F) << 14) | ((id3[8] & 0x7F) << 7) | (id3[9] & 0x7F)) +
                  ((id3[5] & 0x10) ? 10 : 0);
    }
    uint8_t magic[4];
    if (bytes.ReadExact(offset, magic, 4) != Error::None || !Tag(magic, "fLaC")) return;
    offset += 4;
    for (unsigned count = 0; count < kMaxChunks; ++count)
    {
        uint8_t header[4];
        if (bytes.ReadExact(offset, header, 4) != Error::None) return;
        const uint64_t size = (static_cast<uint32_t>(header[1]) << 16) | (header[2] << 8) | header[3];
        const uint64_t body = offset + 4;
        if ((header[0] & 0x7F) == 4)
        {
            Range range(bytes, body, std::min(body + size, bytes.Size()));
            ParseComments(range, loop);
            break;
        }
        if (header[0] & 0x80) break;  // the last block
        offset = body + size;
    }
    Finish(info, loop);
}

void ReadOggComments(Bytes& bytes, Info& info, bool flac)
{
    LoopComments loop;
    OggPacket packet(bytes);
    uint8_t head[7];
    if (!packet.Start(1)) return;
    if (flac)
    {
        // Ogg FLAC: the second packet is the VORBIS_COMMENT metadata block.
        if (!packet.Read(head, 4) || (head[0] & 0x7F) != 4) return;
    }
    else if (!packet.Read(head, 7) || head[0] != 3 || std::memcmp(head + 1, "vorbis", 6) != 0)
        return;
    ParseComments(packet, loop);
    Finish(info, loop);
}

}  // namespace CardenzaHAL::Sample::Internal

// sample/sample_reader.h (and sample/file_source.h): every format against known samples, every conversion, the pools
// and their floors, streaming at odd positions, the transcoder, and malformed, truncated and mutated files.
//   CardenzaSampleTests <tests/sample_fixtures>
// Built a second time with the decoders turned off (CardenzaSampleNoDecoderTests, CARDENZA_SAMPLE_TEST_NO_DECODERS).
// The fixtures are made by tests/sample_fixtures/make_fixtures.py; files of other shapes are built here.

#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "sample/internal/decoding.h"  // the stack each format needs (TestStack)
#include "sample/sample_reader.h"
#ifndef _MSC_VER
#include <unistd.h>

#include "sample/file_source.h"
#endif

using namespace CardenzaHAL::Sample;

namespace {

std::string g_fixtures;
using Bytes = std::vector<uint8_t>;

// ---- Test doubles --------------------------------------------------------------------------------------------

// Three heaps of chosen sizes; every block remembered (leaks show), allocations can be made to fail.
class TestHeaps final : public Heaps {
public:
    std::size_t total[3] = {2u << 20, 300u << 10, 200u << 10};
    std::size_t used[3] = {};
    std::size_t allocations[3] = {};
    long failAt = -1;  // this allocation (counted from 0) fails
    long count = 0;
    std::size_t stackLeft = SIZE_MAX;
    std::map<void*, std::pair<Heap, std::size_t>> blocks;

    std::size_t TotalBytes(Heap heap) override { return total[Index(heap)]; }
    std::size_t FreeBytes(Heap heap) override { return total[Index(heap)] - used[Index(heap)]; }
    std::size_t LargestBlock(Heap heap) override { return FreeBytes(heap); }
    void* Allocate(Heap heap, std::size_t bytes) override
    {
        if (failAt >= 0 && count++ == failAt) return nullptr;
        if (bytes > FreeBytes(heap)) return nullptr;
        void* block = std::malloc(bytes);
        assert(block != nullptr);
        std::memset(block, 0xA5, bytes);
        blocks[block] = {heap, bytes};
        used[Index(heap)] += bytes;
        ++allocations[Index(heap)];
        return block;
    }
    void Free(void* block) override
    {
        if (block == nullptr) return;
        auto found = blocks.find(block);
        assert(found != blocks.end());
        used[Index(found->second.first)] -= found->second.second;
        blocks.erase(found);
        std::free(block);
    }
    std::size_t StackLeft() override { return stackLeft; }
    std::size_t Outstanding() const { return blocks.size(); }
    static int Index(Heap heap) { return heap == Heap::Psram ? 0 : (heap == Heap::Internal ? 1 : 2); }
};

class TestAllocator final : public Allocator {
public:
    std::map<void*, std::size_t> blocks;
    std::size_t limit = SIZE_MAX;
    void* Allocate(std::size_t bytes) override
    {
        if (bytes > limit) return nullptr;
        void* block = std::malloc(bytes);
        blocks[block] = bytes;
        return block;
    }
    void Free(void* block) override
    {
        assert(blocks.count(block) == 1);
        blocks.erase(block);
        std::free(block);
    }
};

// A file read through the bounce block (no Data()), which can fail from a given offset on.
class FileLike final : public Source {
public:
    explicit FileLike(const Bytes& bytes) : bytes_(bytes) {}
    uint64_t failFrom = UINT64_MAX;
    std::size_t reads = 0;
    std::vector<std::pair<uint64_t, std::size_t>> log;
    uint64_t Size() const override { return bytes_.size(); }
    bool Read(uint64_t offset, void* destination, std::size_t bytes, std::size_t& got) override
    {
        ++reads;
        log.emplace_back(offset, bytes);
        got = 0;
        if (offset + bytes > failFrom) return false;
        if (offset >= bytes_.size()) return true;
        got = static_cast<std::size_t>(std::min<uint64_t>(bytes, bytes_.size() - offset));
        std::memcpy(destination, bytes_.data() + offset, got);
        return true;
    }

private:
    const Bytes& bytes_;
};

class MemoryWriter final : public Writer {
public:
    Bytes bytes;
    uint64_t failFrom = UINT64_MAX;
    std::vector<std::pair<uint64_t, std::size_t>> writes;
    bool Write(uint64_t offset, const void* data, std::size_t n) override
    {
        if (offset + n > failFrom) return false;
        writes.emplace_back(offset, n);
        if (bytes.size() < offset + n) bytes.resize(offset + n);
        std::memcpy(bytes.data() + offset, data, n);
        return true;
    }
};

// ---- Files -----------------------------------------------------------------------------------------------------

Bytes ReadFixture(const char* name)
{
    const std::string path = g_fixtures + "/" + name;
    FILE* file = std::fopen(path.c_str(), "rb");
    if (file == nullptr)
    {
        std::fprintf(stderr, "missing fixture %s\n", path.c_str());
        std::exit(1);
    }
    Bytes bytes;
    uint8_t block[4096];
    std::size_t n;
    while ((n = std::fread(block, 1, sizeof(block), file)) > 0) bytes.insert(bytes.end(), block, block + n);
    std::fclose(file);
    return bytes;
}

void Put16(Bytes& b, uint32_t v, bool big = false)
{
    if (big) b.insert(b.end(), {uint8_t(v >> 8), uint8_t(v)});
    else b.insert(b.end(), {uint8_t(v), uint8_t(v >> 8)});
}
void Put32(Bytes& b, uint32_t v, bool big = false)
{
    if (big) b.insert(b.end(), {uint8_t(v >> 24), uint8_t(v >> 16), uint8_t(v >> 8), uint8_t(v)});
    else b.insert(b.end(), {uint8_t(v), uint8_t(v >> 8), uint8_t(v >> 16), uint8_t(v >> 24)});
}
void PutTag(Bytes& b, const char* tag) { b.insert(b.end(), tag, tag + 4); }

// A RIFF / RIFX / AIFF file from chunks; sizes as they should be unless told otherwise.
struct Chunks {
    struct Chunk {
        std::string id;
        Bytes body;
        int64_t size = -1;  // the size written, when not the body's
    };
    std::vector<Chunk> list;
    void Add(const char* id, Bytes body, int64_t size = -1) { list.push_back({id, std::move(body), size}); }
    Bytes Riff(const char* riff = "RIFF", const char* form = "WAVE", bool big = false, int64_t riffSize = -1) const
    {
        Bytes out;
        PutTag(out, riff);
        Put32(out, 0, big);
        PutTag(out, form);
        for (const Chunk& c : list)
        {
            PutTag(out, c.id.c_str());
            Put32(out, c.size >= 0 ? static_cast<uint32_t>(c.size) : static_cast<uint32_t>(c.body.size()), big);
            out.insert(out.end(), c.body.begin(), c.body.end());
            if (c.body.size() & 1) out.push_back(0);
        }
        const uint32_t size = riffSize >= 0 ? static_cast<uint32_t>(riffSize) : static_cast<uint32_t>(out.size() - 8);
        Bytes word;
        Put32(word, size, big);
        std::copy(word.begin(), word.end(), out.begin() + 4);
        return out;
    }
};

Bytes Fmt(uint16_t tag, uint16_t channels, uint32_t rate, uint16_t bits, uint16_t blockAlign, bool big = false, Bytes extra = {})
{
    Bytes f;
    Put16(f, tag, big);
    Put16(f, channels, big);
    Put32(f, rate, big);
    Put32(f, rate * blockAlign, big);
    Put16(f, blockAlign, big);
    Put16(f, bits, big);
    if (!extra.empty())
    {
        Put16(f, static_cast<uint32_t>(extra.size()), big);
        f.insert(f.end(), extra.begin(), extra.end());
    }
    return f;
}

Bytes Extensible(uint16_t channels, uint32_t rate, uint16_t bits, uint16_t validBits, uint32_t mask, uint16_t subTag)
{
    Bytes extra;
    Put16(extra, validBits);
    Put32(extra, mask);
    Put16(extra, subTag);
    const uint8_t tail[14] = {0x00, 0x00, 0x00, 0x00, 0x10, 0x00, 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71};
    extra.insert(extra.end(), tail, tail + 14);
    const uint16_t container = static_cast<uint16_t>((bits + 7) / 8);
    return Fmt(0xFFFE, channels, rate, bits, static_cast<uint16_t>(channels * container), false, extra);
}

Bytes Smpl(uint32_t root, uint32_t fraction, std::vector<std::array<uint32_t, 3>> loops, uint32_t countField = UINT32_MAX)
{
    Bytes s;
    Put32(s, 0);
    Put32(s, 0);
    Put32(s, 22675);
    Put32(s, root);
    Put32(s, fraction);
    Put32(s, 0);
    Put32(s, 0);
    Put32(s, countField == UINT32_MAX ? static_cast<uint32_t>(loops.size()) : countField);
    Put32(s, 0);
    for (auto& l : loops)
    {
        Put32(s, 1);
        Put32(s, l[0]);
        Put32(s, l[1]);
        Put32(s, l[2]);
        Put32(s, 0);
        Put32(s, 3);
    }
    return s;
}

void PutExtended(Bytes& b, uint32_t rate)
{
    int msb = 31;
    while (msb > 0 && !(rate & (1u << msb))) --msb;
    const uint16_t exponent = static_cast<uint16_t>(16383 + msb);
    const uint64_t mantissa = static_cast<uint64_t>(rate) << (63 - msb);
    Put16(b, exponent, true);
    Put32(b, static_cast<uint32_t>(mantissa >> 32), true);
    Put32(b, static_cast<uint32_t>(mantissa), true);
}

Bytes Comm(int16_t channels, uint32_t frames, int16_t bits, uint32_t rate, const char* compression = nullptr)
{
    Bytes c;
    Put16(c, static_cast<uint16_t>(channels), true);
    Put32(c, frames, true);
    Put16(c, static_cast<uint16_t>(bits), true);
    PutExtended(c, rate);
    if (compression != nullptr)
    {
        PutTag(c, compression);
        c.push_back(0);  // an empty name
        c.push_back(0);
    }
    return c;
}

Bytes Ssnd(const Bytes& samples, uint32_t offset = 0)
{
    Bytes s;
    Put32(s, offset, true);
    Put32(s, 0, true);
    s.insert(s.end(), offset, 0);
    s.insert(s.end(), samples.begin(), samples.end());
    return s;
}

// The test's own reading of the sources: Python's wave module writes a 44-byte header.
std::vector<int32_t> SourceSamples(const char* name, int width)
{
    const Bytes bytes = ReadFixture(name);
    std::vector<int32_t> samples;
    for (std::size_t i = 44; i + width <= bytes.size(); i += width)
    {
        int32_t v = 0;
        for (int k = width - 1; k >= 0; --k) v = (v << 8) | bytes[i + k];
        if (width == 2) v = static_cast<int16_t>(v);
        else v = (v << 8) >> 8;  // 24-bit
        samples.push_back(v);
    }
    return samples;
}

std::vector<int16_t> RawS16(const char* name)
{
    const Bytes bytes = ReadFixture(name);
    std::vector<int16_t> samples(bytes.size() / 2);
    for (std::size_t i = 0; i < samples.size(); ++i) samples[i] = static_cast<int16_t>(bytes[2 * i] | (bytes[2 * i + 1] << 8));
    return samples;
}

// ---- Helpers ---------------------------------------------------------------------------------------------------

LoadOptions As(Type type, Channels channels = Channels::Keep, uint16_t pick = 0)
{
    LoadOptions options;
    options.conversion.type = type;
    options.conversion.channels = channels;
    options.conversion.pick = pick;
    return options;
}

Error LoadBytes(const Bytes& bytes, Sample& sample, const LoadOptions& options, TestHeaps& heaps, bool throughBounce = false)
{
    if (throughBounce)
    {
        FileLike file(bytes);
        return Load(file, heaps, sample, options);
    }
    MemorySource memory(bytes.data(), bytes.size());
    return Load(memory, heaps, sample, options);
}

Info ProbeBytes(const Bytes& bytes, Error expected = Error::None, int line = __builtin_LINE())
{
    TestHeaps heaps;
    MemorySource memory(bytes.data(), bytes.size());
    Info info;
    const Error error = Probe(memory, heaps, info);
    if (error != expected) std::fprintf(stderr, "line %d: probe says %s, expected %s\n", line, ErrorText(error), ErrorText(expected));
    assert(error == expected);
    assert(heaps.Outstanding() == 0);
    return info;
}

std::vector<int16_t> LoadInt16(const Bytes& bytes, Channels channels = Channels::Keep, bool throughBounce = false, uint16_t pick = 0)
{
    TestHeaps heaps;
    Sample sample;
    const Error error = LoadBytes(bytes, sample, As(Type::Int16, channels, pick), heaps, throughBounce);
    if (error != Error::None) std::fprintf(stderr, "load: %s\n", ErrorText(error));
    assert(error == Error::None);
    assert(sample.Int16() != nullptr);
    std::vector<int16_t> out(sample.Int16(), sample.Int16() + sample.Frames() * sample.Channels());
    sample.Reset();
    assert(heaps.Outstanding() == 0);
    return out;
}

int16_t Round16(int64_t value, int bits)
{
    // A `bits`-bit sample as 16 bits, rounded half up and clamped, as the library narrows.
    if (bits <= 16) return static_cast<int16_t>(value << (16 - bits));
    const int shift = bits - 16;
    const int64_t r = (value + (int64_t(1) << (shift - 1))) >> shift;
    return static_cast<int16_t>(std::clamp<int64_t>(r, -32768, 32767));
}

double SnrDb(const std::vector<int16_t>& got, const std::vector<int32_t>& want, std::size_t channels, std::size_t frames, int lag = 0)
{
    double signal = 0, noise = 0;
    for (std::size_t f = 64; f + 64 < frames; ++f)
        for (std::size_t c = 0; c < channels; ++c)
        {
            const long long index = static_cast<long long>(f) + lag;
            if (index < 0 || static_cast<std::size_t>(index) * channels + c >= got.size()) continue;
            const double w = want[f * channels + c];
            const double g = got[static_cast<std::size_t>(index) * channels + c];
            signal += w * w;
            noise += (w - g) * (w - g);
        }
    return 10 * std::log10(signal / std::max(noise, 1.0));
}

// ---- Tests -----------------------------------------------------------------------------------------------------

void TestNames()
{
    for (int e = 0; e <= static_cast<int>(Error::StackTooSmall); ++e) assert(std::strlen(ErrorText(static_cast<Error>(e))) > 0);
    assert(std::strcmp(ErrorText(Error::Truncated), "file ends early") == 0);
    assert(std::strcmp(ContainerName(Container::Aifc), "AIFF-C") == 0);
    assert(std::strcmp(CodecName(Codec::ImaAdpcm), "IMA ADPCM") == 0);
    assert(FormatBytes(Format::S24) == 3 && FormatBytes(Format::F64) == 8 && FormatBytes(Format::U8) == 1);
    Info info;
    info.frames = 22050;
    info.sampleRate = 44100;
    assert(info.DurationMs() == 500 && std::fabs(info.Seconds() - 0.5f) < 1e-6f);
    info.channels = 6;
    info.format = Format::S24;
    assert(OutputFrameBytes(info, {Type::Native, Channels::Keep, 0}) == 18);
    assert(OutputFrameBytes(info, {Type::Int16, Channels::Stereo, 0}) == 4);
    assert(OutputFrameBytes(info, {Type::Float32, Channels::Pick, 3}) == 4);
    std::puts("names: ok");
}

// PCM and float in every container, made by FFmpeg, against the source.
void TestPcmContainers()
{
    const std::vector<int32_t> s16 = SourceSamples("source16.wav", 2);
    const std::vector<int32_t> s24 = SourceSamples("source24.wav", 3);
    struct Case {
        const char* name;
        Container container;
        Codec codec;
        Format format;
        bool big;
        uint16_t channels;
        bool from24;
        int tolerance;  // in 16-bit steps (FFmpeg truncates to 8 bits)
    };
    const Case cases[] = {
        {"ext24.wav", Container::Wav, Codec::Pcm, Format::S24, false, 2, true, 0},
        {"six.wav", Container::Wav, Codec::Pcm, Format::S16, false, 6, false, 0},
        {"u8.wav", Container::Wav, Codec::Pcm, Format::U8, false, 2, false, 256},
        {"f32.wav", Container::Wav, Codec::Float, Format::F32, false, 2, false, 0},
        {"f64.wav", Container::Wav, Codec::Float, Format::F64, false, 2, false, 0},
        {"rf64.wav", Container::Rf64, Codec::Pcm, Format::S16, false, 2, false, 0},
        {"pcm24.w64", Container::Wave64, Codec::Pcm, Format::S24, false, 2, true, 0},
        {"aiff16.aiff", Container::Aiff, Codec::Pcm, Format::S16, true, 2, false, 0},
        {"aiff24.aiff", Container::Aiff, Codec::Pcm, Format::S24, true, 2, true, 0},
        {"aiff8.aiff", Container::Aiff, Codec::Pcm, Format::S8, false, 2, false, 256},
        {"sowt.aifc", Container::Aifc, Codec::Pcm, Format::S16, false, 2, false, 0},
        {"fl32.aifc", Container::Aifc, Codec::Float, Format::F32, true, 2, false, 0},
        {"fl64.aifc", Container::Aifc, Codec::Float, Format::F64, true, 2, false, 0},
    };
    for (const Case& c : cases)
    {
        const Bytes bytes = ReadFixture(c.name);
        const Info info = ProbeBytes(bytes);
        assert(info.container == c.container && info.codec == c.codec && info.format == c.format);
        assert(info.channels == c.channels && info.sampleRate == 22050 && info.frames == 256);
        assert(info.seeking == Seeking::Instant);
        if (c.format != Format::S8 && c.format != Format::U8) assert(info.bigEndian == c.big);
        if (c.channels == 6) assert(info.channelMask == 0x3F);
        for (bool bounce : {false, true})
        {
            const std::vector<int16_t> got = LoadInt16(bytes, Channels::Keep, bounce);
            assert(got.size() == 256u * c.channels);
            for (std::size_t f = 0; f < 256; ++f)
                for (std::size_t ch = 0; ch < c.channels; ++ch)
                {
                    const std::size_t sourceChannel = ch % 2;
                    const int want = c.from24 ? Round16(s24[f * 2 + sourceChannel], 24) : s16[f * 2 + sourceChannel];
                    if (std::abs(got[f * c.channels + ch] - want) > c.tolerance)
                    {
                        std::fprintf(stderr, "%s frame %zu channel %zu: %d, want %d\n", c.name, f, ch, got[f * c.channels + ch], want);
                        assert(false);
                    }
                }
        }
        // Native: the file's own samples, little-endian in memory.
        TestHeaps heaps;
        Sample native;
        assert(LoadBytes(bytes, native, As(Type::Native), heaps) == Error::None);
        assert(native.SampleFormat() == c.format && native.Channels() == c.channels && native.Frames() == 256);
        const uint8_t* data = static_cast<const uint8_t*>(native.Data());
        if (c.format == Format::S24)
            for (std::size_t i = 0; i < 512; ++i)
            {
                const int32_t v = static_cast<int32_t>((data[3 * i] << 8) | (data[3 * i + 1] << 16) | (data[3 * i + 2] << 24)) >> 8;
                assert(v == s24[i]);
            }
        if (c.format == Format::S16 && c.channels == 2)
            for (std::size_t i = 0; i < 512; ++i) assert(static_cast<int16_t>(data[2 * i] | (data[2 * i + 1] << 8)) == s16[i]);
        if (c.format == Format::F32)
            for (std::size_t i = 0; i < 512; ++i)
            {
                float v;
                std::memcpy(&v, data + 4 * i, 4);
                assert(v == static_cast<float>(s16[i] / 32768.0));
            }
        if (c.format == Format::F64)
            for (std::size_t i = 0; i < 512; ++i)
            {
                double v;
                std::memcpy(&v, data + 8 * i, 8);
                assert(v == s16[i] / 32768.0);
            }
        native.Reset();
        assert(heaps.Outstanding() == 0);
    }
    std::puts("pcm containers: ok");
}

// IMA ADPCM in WAV as the IMA's reference describes it (its shifts: FFmpeg multiplies instead, which rounds otherwise
// by a few steps), written here from the format's description, independently of the library's decoder.
std::vector<int16_t> ReferenceImaWav(const Bytes& file, uint16_t channels, uint32_t blockBytes, uint32_t frames)
{
    static const int kSteps[89] = {7,     8,     9,     10,    11,    12,    13,    14,    16,    17,    19,    21,    23,    25,    28,
                                   31,    34,    37,    41,    45,    50,    55,    60,    66,    73,    80,    88,    97,    107,   118,
                                   130,   143,   157,   173,   190,   209,   230,   253,   279,   307,   337,   371,   408,   449,   494,
                                   544,   598,   658,   724,   796,   876,   963,   1060,  1166,  1282,  1411,  1552,  1707,  1878,  2066,
                                   2272,  2499,  2749,  3024,  3327,  3660,  4026,  4428,  4871,  5358,  5894,  6484,  7132,  7845,  8630,
                                   9493,  10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767};
    static const int kIndex[8] = {-1, -1, -1, -1, 2, 4, 6, 8};
    std::size_t data = 12;
    while (!(file[data] == 'd' && file[data + 1] == 'a' && file[data + 2] == 't' && file[data + 3] == 'a'))
        data += 8 + (file[data + 4] | (file[data + 5] << 8)) + (file[data + 4] & 1);
    data += 8;
    std::vector<int16_t> out;
    for (std::size_t block = data; out.size() < static_cast<std::size_t>(frames) * channels; block += blockBytes)
    {
        const uint32_t blockFrames = (blockBytes - 4u * channels) * 2 / channels + 1;
        std::vector<int> predictor(channels), index(channels);
        std::vector<int16_t> samples(static_cast<std::size_t>(blockFrames) * channels);
        for (uint16_t c = 0; c < channels; ++c)
        {
            predictor[c] = static_cast<int16_t>(file[block + 4 * c] | (file[block + 4 * c + 1] << 8));
            index[c] = file[block + 4 * c + 2];
            samples[c] = static_cast<int16_t>(predictor[c]);
        }
        for (uint32_t group = 0; group < (blockFrames - 1) / 8; ++group)
            for (uint16_t c = 0; c < channels; ++c)
                for (int k = 0; k < 8; ++k)
                {
                    const uint8_t byte = file[block + 4u * channels + (group * channels + c) * 4 + k / 2];
                    const int nibble = k % 2 == 0 ? byte & 0x0F : byte >> 4;
                    const int step = kSteps[index[c]];
                    int diff = step >> 3;
                    if (nibble & 4) diff += step;
                    if (nibble & 2) diff += step >> 1;
                    if (nibble & 1) diff += step >> 2;
                    predictor[c] = std::clamp(predictor[c] + ((nibble & 8) ? -diff : diff), -32768, 32767);
                    index[c] = std::clamp(index[c] + kIndex[nibble & 7], 0, 88);
                    samples[(1 + group * 8 + k) * channels + c] = static_cast<int16_t>(predictor[c]);
                }
        out.insert(out.end(), samples.begin(), samples.end());
    }
    out.resize(static_cast<std::size_t>(frames) * channels);
    return out;
}

// A-law, mu-law and the ADPCMs: sample for sample what FFmpeg's decoders make of the same files (IMA ADPCM in WAV: what
// the IMA's reference makes, and FFmpeg's within a few steps).
void TestCodecsAgainstReferences()
{
    const std::vector<int32_t> s16 = SourceSamples("source16.wav", 2);
    struct Case {
        const char* name;
        const char* reference;
        Codec codec;
        Container container;
        uint32_t frames;
        double snr;  // against the source, dB
    };
    const Case cases[] = {
        {"alaw.wav", "alaw.s16", Codec::ALaw, Container::Wav, 2205, 30},
        {"ulaw.wav", "ulaw.s16", Codec::MuLaw, Container::Wav, 2205, 30},
        {"ulaw.aifc", "ulaw.s16", Codec::MuLaw, Container::Aifc, 2205, 30},
        {"ima.wav", "ima.s16", Codec::ImaAdpcm, Container::Wav, 2205, 18},
        {"ms.wav", "ms.s16", Codec::MsAdpcm, Container::Wav, 2205, 18},
        {"ima4.aifc", "ima4.s16", Codec::AppleIma4, Container::Aifc, 2240, 18},
    };
    for (const Case& c : cases)
    {
        const Bytes bytes = ReadFixture(c.name);
        const Info info = ProbeBytes(bytes);
        assert(info.codec == c.codec && info.container == c.container && info.frames == c.frames);
        assert(info.channels == 2 && info.format == Format::S16);
        assert(info.seeking == (c.codec == Codec::AppleIma4 ? Seeking::Search : Seeking::Instant));
        // FFmpeg decodes ADPCM blocks whole; the files' fact chunks say how much of the last one is samples.
        const std::vector<int16_t> ffmpeg = RawS16(c.reference);
        assert(ffmpeg.size() >= c.frames * 2u);
        const bool ima = c.codec == Codec::ImaAdpcm;
        const std::vector<int16_t> reference = ima ? ReferenceImaWav(bytes, 2, info.blockBytes, c.frames) : ffmpeg;
        for (bool bounce : {false, true})
        {
            const std::vector<int16_t> got = LoadInt16(bytes, Channels::Keep, bounce);
            assert(got.size() == c.frames * 2u);
            for (std::size_t i = 0; i < got.size(); ++i)
                if (got[i] != reference[i] || std::abs(got[i] - ffmpeg[i]) > (ima ? 48 : 0))
                {
                    std::fprintf(stderr, "%s sample %zu: %d, reference %d, FFmpeg %d\n", c.name, i, got[i], reference[i], ffmpeg[i]);
                    assert(false);
                }
            const double snr = SnrDb(got, s16, 2, 2205);
            if (snr < c.snr) std::fprintf(stderr, "%s: %.1f dB\n", c.name, snr);
            assert(snr >= c.snr);
        }
    }
    std::puts("a-law, mu-law, adpcm: ok");
}

void TestFlac()
{
    const std::vector<int32_t> s16 = SourceSamples("source16.wav", 2);
    const std::vector<int32_t> s24 = SourceSamples("source24.wav", 3);
    for (const char* name : {"flac16.flac", "flac-nolength.flac", "oggflac.oga"})
    {
        const Bytes bytes = ReadFixture(name);
        const Info info = ProbeBytes(bytes);
        assert(info.codec == Codec::Flac && info.frames == 2205 && info.channels == 2 && info.bits == 16 && info.format == Format::S16);
        assert(info.seeking == Seeking::Search);
        assert(info.container == (name[0] == 'o' ? Container::OggFlac : Container::Flac));
        for (bool bounce : {false, true})
        {
            const std::vector<int16_t> got = LoadInt16(bytes, Channels::Keep, bounce);
            assert(got.size() == s16.size());
            for (std::size_t i = 0; i < got.size(); ++i) assert(got[i] == s16[i]);
        }
    }
    // Loops from comments: LOOPSTART + LOOPLENGTH (FLAC), LOOPSTART + LOOPEND (Ogg FLAC); the long comment skipped.
    Info info = ProbeBytes(ReadFixture("flac16.flac"));
    assert(info.loop.mode == LoopMode::Forward && info.loop.start == 100 && info.loop.end == 1100 && info.loopCount == 1);
    info = ProbeBytes(ReadFixture("oggflac.oga"));
    assert(info.loop.mode == LoopMode::Forward && info.loop.start == 300 && info.loop.end == 900);
    info = ProbeBytes(ReadFixture("flac-nolength.flac"));
    assert(info.loop.mode == LoopMode::None);

    const Bytes flac24 = ReadFixture("flac24.flac");
    info = ProbeBytes(flac24);
    assert(info.bits == 24 && info.format == Format::S24 && info.frames == 2205);
    TestHeaps heaps;
    Sample native;
    assert(LoadBytes(flac24, native, As(Type::Native), heaps, true) == Error::None);
    assert(native.SampleFormat() == Format::S24 && native.Frames() == 2205);
    const uint8_t* data = static_cast<const uint8_t*>(native.Data());
    for (std::size_t i = 0; i < s24.size(); ++i)
    {
        const int32_t v = static_cast<int32_t>((data[3 * i] << 8) | (data[3 * i + 1] << 16) | (data[3 * i + 2] << 24)) >> 8;
        assert(v == s24[i]);
    }
    native.Reset();
    const std::vector<int16_t> rounded = LoadInt16(flac24);
    for (std::size_t i = 0; i < s24.size(); ++i) assert(rounded[i] == Round16(s24[i], 24));
    assert(heaps.Outstanding() == 0);
    std::puts("flac: ok");
}

void TestLossy()
{
    const std::vector<int32_t> s16 = SourceSamples("source16.wav", 2);
    // MP3 with LAME's tag: gapless, so its frames line up with the source's.
    Bytes bytes = ReadFixture("mp3-lame.mp3");
    Info info = ProbeBytes(bytes);
    assert(info.container == Container::Mp3 && info.codec == Codec::Mp3 && info.frames == 2205 && info.channels == 2);
    assert(info.format == Format::S16 && info.seeking == Seeking::FromStart);
    std::vector<int16_t> got = LoadInt16(bytes, Channels::Keep, true);
    assert(got.size() == 2205u * 2);
    double snr = SnrDb(got, s16, 2, 2205);
    std::printf("  mp3 (64 kbit/s, gapless): %.1f dB\n", snr);
    assert(snr > 12);
    // No Xing / Info header, an ID3v2 tag in front, mono: its frames counted; the encoder's delay is in them.
    bytes = ReadFixture("mp3-noxing.mp3");
    info = ProbeBytes(bytes);
    assert(info.channels == 1 && info.frames >= 2205 && info.frames % 576 == 0);
    got = LoadInt16(bytes, Channels::Keep, true);
    std::vector<int32_t> mono(2205);
    for (std::size_t f = 0; f < 2205; ++f) mono[f] = (s16[2 * f] + s16[2 * f + 1]) / 2;
    double best = -100;
    for (int lag = 0; lag < 1700; ++lag) best = std::max(best, SnrDb(got, mono, 1, 2205, lag));
    std::printf("  mp3 (no Xing, mono, best lag): %.1f dB\n", best);
    assert(best > 6);
    // Ogg Vorbis: its loop comments, its samples.
    bytes = ReadFixture("vorbis.ogg");
    info = ProbeBytes(bytes);
    assert(info.container == Container::OggVorbis && info.codec == Codec::Vorbis && info.frames == 2205);
    assert(info.format == Format::F32 && info.seeking == Seeking::Search);
    assert(info.loop.mode == LoopMode::Forward && info.loop.start == 200 && info.loop.end == 1500);
    got = LoadInt16(bytes, Channels::Keep, true);
    snr = SnrDb(got, s16, 2, 2205);
    std::printf("  vorbis (q4): %.1f dB\n", snr);
    assert(snr > 15);
    // MPEG-1 Layer II (no LAME tag: the encoder's delay is in its frames).
    bytes = ReadFixture("layer2.mp2");
    info = ProbeBytes(bytes);
    assert(info.container == Container::Mp3 && info.channels == 2 && info.frames >= 2205 && info.frames % 1152 == 0);
    got = LoadInt16(bytes, Channels::Keep, true);
    best = -100;
    for (int lag = 0; lag < 1200; ++lag) best = std::max(best, SnrDb(got, s16, 2, 2205, lag));
    std::printf("  mp2 (128 kbit/s, best lag): %.1f dB\n", best);
    assert(best > 15);
    // Opus is Ogg too, but not decoded here.
    ProbeBytes(ReadFixture("opus.opus"), Error::Unsupported);
    std::puts("mp3, vorbis: ok");
}

// Every conversion of every stored format, against values computed here.
void TestConversions()
{
    struct Stored {
        Format format;
        uint16_t tag;
        uint16_t bits;
    };
    const Stored stored[] = {{Format::U8, 1, 8}, {Format::S16, 1, 16}, {Format::S24, 1, 24}, {Format::S32, 1, 32}, {Format::F32, 3, 32}, {Format::F64, 3, 64}};
    const uint32_t frames = 300;
    for (const Stored& s : stored)
        for (uint16_t channels : {1, 2, 3, 8})
        {
            // Values as doubles in -1..1 (a few past full scale for the floats), then stored as the format stores them.
            std::vector<double> values(frames * channels);
            Bytes data;
            uint32_t seed = 12345u + channels;
            for (std::size_t i = 0; i < values.size(); ++i)
            {
                seed = seed * 1103515245u + 12345u;
                double v = static_cast<int32_t>(seed) / 2147483648.0;
                if (i % 97 == 0) v = 1.0;
                if (i % 89 == 0) v = -1.0;
                switch (s.format)
                {
                case Format::U8:
                {
                    const int q = std::clamp(static_cast<int>(std::lround(v * 128)), -128, 127);
                    data.push_back(static_cast<uint8_t>(q + 128));
                    values[i] = q;
                    break;
                }
                case Format::S16:
                {
                    const int q = std::clamp(static_cast<int>(std::lround(v * 32768)), -32768, 32767);
                    Put16(data, static_cast<uint16_t>(q));
                    values[i] = q;
                    break;
                }
                case Format::S24:
                {
                    const int q = std::clamp(static_cast<int>(std::lround(v * 8388608)), -8388608, 8388607);
                    data.insert(data.end(), {uint8_t(q), uint8_t(q >> 8), uint8_t(q >> 16)});
                    values[i] = q;
                    break;
                }
                case Format::S32:
                {
                    const int64_t q = std::clamp<int64_t>(std::llround(v * 2147483648.0), INT32_MIN, INT32_MAX);
                    Put32(data, static_cast<uint32_t>(q));
                    values[i] = static_cast<double>(q);
                    break;
                }
                case Format::F32:
                {
                    const float f = static_cast<float>(i % 101 == 0 ? v * 1.5 : v);
                    uint32_t b;
                    std::memcpy(&b, &f, 4);
                    Put32(data, b);
                    values[i] = f;
                    break;
                }
                default:
                {
                    const double d = i % 101 == 0 ? v * 1.5 : v;
                    uint64_t b;
                    std::memcpy(&b, &d, 8);
                    Put32(data, static_cast<uint32_t>(b));
                    Put32(data, static_cast<uint32_t>(b >> 32));
                    values[i] = d;
                    break;
                }
                }
            }
            const bool isFloat = s.format == Format::F32 || s.format == Format::F64;
            // A sample as the library sees it: an integer with its bits at the top, or a float.
            auto top = [&](std::size_t i) -> double {
                if (isFloat)
                {
                    const float f = static_cast<float>(values[i]);
                    if (f >= 1.0f) return 2147483647.0;
                    if (f <= -1.0f) return -2147483648.0;
                    return std::trunc(static_cast<double>(f) * 2147483648.0);
                }
                return values[i] * std::ldexp(1.0, 32 - s.bits);
            };
            auto toInt16 = [](double topValue) { return std::clamp(std::floor((topValue + 32768.0) / 65536.0), -32768.0, 32767.0); };
            auto toFloat = [&](std::size_t i) -> double {
                if (isFloat) return std::clamp(static_cast<double>(static_cast<float>(values[i])), -1e9, 1e9);
                return values[i] * std::ldexp(1.0, 1 - s.bits);
            };
            const uint16_t blockAlign = static_cast<uint16_t>(channels * FormatBytes(s.format));
            Chunks chunks;
            chunks.Add("fmt ", s.tag == 3 ? Fmt(3, channels, 8000, s.bits, blockAlign) : Fmt(1, channels, 8000, s.bits, blockAlign));
            chunks.Add("data", data);
            const Bytes file = chunks.Riff();
            for (Type type : {Type::Int16, Type::Float32, Type::Native})
                for (Channels mode : {Channels::Keep, Channels::Mono, Channels::Stereo, Channels::Pick})
                {
                    const uint16_t pick = static_cast<uint16_t>(channels - 1);
                    TestHeaps heaps;
                    Sample sample;
                    const Error error = LoadBytes(file, sample, As(type, mode, pick), heaps, channels == 3);
                    assert(error == Error::None);
                    const uint16_t out = sample.Channels();
                    assert(out == (mode == Channels::Keep ? channels : (mode == Channels::Stereo ? 2 : 1)));
                    assert(sample.Frames() == frames);
                    const Format format = sample.SampleFormat();
                    assert(format == (type == Type::Int16 ? Format::S16 : (type == Type::Float32 ? Format::F32 : s.format)));
                    for (uint32_t f = 0; f < frames; ++f)
                        for (uint16_t oc = 0; oc < out; ++oc)
                        {
                            // Which source samples make this one.
                            std::vector<std::size_t> from;
                            if (mode == Channels::Keep) from = {f * channels + oc};
                            else if (mode == Channels::Pick) from = {f * channels + pick};
                            else if (mode == Channels::Stereo) from = {f * channels + (channels > 1 ? oc : 0)};
                            else
                                for (uint16_t c = 0; c < channels; ++c) from.push_back(f * channels + c);
                            const std::size_t index = static_cast<std::size_t>(f) * out + oc;
                            const uint8_t* p = static_cast<const uint8_t*>(sample.Data()) + index * FormatBytes(format);
                            if (format == Format::F32 || format == Format::F64)
                            {
                                double got;
                                if (format == Format::F32)
                                {
                                    float g;
                                    std::memcpy(&g, p, 4);
                                    got = g;
                                }
                                else
                                    std::memcpy(&got, p, 8);
                                double want = 0;
                                for (std::size_t i : from) want += toFloat(i);
                                want /= static_cast<double>(from.size());
                                if (std::fabs(got - want) > 2e-6 * std::max(1.0, std::fabs(want)))
                                {
                                    std::fprintf(stderr, "format %d ch %u type %d mode %d: %g, want %g\n", int(s.format), channels, int(type), int(mode), got, want);
                                    assert(false);
                                }
                                continue;
                            }
                            double mean = 0;
                            for (std::size_t i : from) mean += top(i);
                            mean /= static_cast<double>(from.size());
                            int64_t got = 0;
                            int64_t want = 0;
                            switch (format)
                            {
                            case Format::U8: got = int64_t(p[0]) - 128; want = static_cast<int64_t>(std::clamp(std::floor((mean + 8388608.0) / 16777216.0), -128.0, 127.0)); break;
                            case Format::S16: got = static_cast<int16_t>(p[0] | (p[1] << 8)); want = static_cast<int64_t>(toInt16(mean)); break;
                            case Format::S24: got = static_cast<int32_t>((p[0] << 8) | (p[1] << 16) | (p[2] << 24)) >> 8; want = static_cast<int64_t>(std::clamp(std::floor((mean + 128.0) / 256.0), -8388608.0, 8388607.0)); break;
                            default:
                            {
                                int32_t v;
                                std::memcpy(&v, p, 4);
                                got = v;
                                want = static_cast<int64_t>(std::clamp(std::round(mean), -2147483648.0, 2147483647.0));
                                break;
                            }
                            }
                            // A mean is exact to its last bit or one off; the 32-bit mean keeps 27 bits.
                            const int64_t tolerance = mode == Channels::Mono && from.size() > 1 ? (format == Format::S32 ? 64 : 1) : 0;
                            if (std::llabs(got - want) > tolerance)
                            {
                                std::fprintf(stderr, "format %d ch %u type %d mode %d frame %u: %lld, want %lld\n", int(s.format), channels, int(type), int(mode), f,
                                             static_cast<long long>(got), static_cast<long long>(want));
                                assert(false);
                            }
                        }
                    sample.Reset();
                    assert(heaps.Outstanding() == 0);
                }
        }
    // Pick beyond the channels: refused.
    TestHeaps heaps;
    Sample sample;
    assert(LoadBytes(ReadFixture("source16.wav"), sample, As(Type::Int16, Channels::Pick, 2), heaps) == Error::BadArgument);
    assert(heaps.Outstanding() == 0);
    std::puts("conversions: ok");
}

// Built WAVs and AIFFs: the cases FFmpeg does not write, and broken ones.
void TestBuiltFiles()
{
    Bytes pcm;
    for (int i = 0; i < 400; ++i) Put16(pcm, static_cast<uint16_t>(i * 50 - 10000));
    // Chunks in any order, unknown chunks skipped, an odd chunk padded, data before fmt.
    {
        Chunks c;
        c.Add("JUNK", Bytes(3, 7));
        c.Add("data", pcm);
        c.Add("LIST", Bytes(9, 1));
        c.Add("fmt ", Fmt(1, 2, 44100, 16, 4));
        const Bytes file = c.Riff();
        const Info info = ProbeBytes(file);
        assert(info.frames == 200 && info.channels == 2 && info.sampleRate == 44100);
        const std::vector<int16_t> got = LoadInt16(file);
        for (int i = 0; i < 400; ++i) assert(got[i] == static_cast<int16_t>(i * 50 - 10000));
    }
    // smpl: loop (inclusive end), root note and its fraction; inst: root note and detune; cue: markers.
    {
        Chunks c;
        c.Add("fmt ", Fmt(1, 1, 44100, 16, 2));
        c.Add("data", pcm);
        c.Add("smpl", Smpl(62, 0x80000000u, {{1, 10, 299}, {0, 5, 6}}));
        Bytes cue;
        Put32(cue, 2);
        for (uint32_t id : {7u, 9u})
        {
            Put32(cue, id);
            Put32(cue, 0);
            PutTag(cue, "data");
            Put32(cue, 0);
            Put32(cue, 0);
            Put32(cue, id * 10);
        }
        c.Add("cue ", cue);
        const Info info = ProbeBytes(c.Riff());
        assert(info.loop.mode == LoopMode::PingPong && info.loop.start == 10 && info.loop.end == 300 && info.loopCount == 2);
        assert(info.rootNote == 62 && info.pitchCents == 50);
        assert(info.markerCount == 2 && info.markers[0].id == 7 && info.markers[0].frame == 70 && info.markers[1].frame == 90);
    }
    {
        Chunks c;
        c.Add("fmt ", Fmt(1, 1, 44100, 16, 2));
        c.Add("data", pcm);
        c.Add("inst", Bytes{64, static_cast<uint8_t>(-10), 0, 0, 127, 0, 127});
        const Info info = ProbeBytes(c.Riff());
        assert(info.rootNote == 64 && info.pitchCents == 10 && info.loop.mode == LoopMode::None);
    }
    // A loop beyond the samples, a smpl too short for its loops: ignored, the file loads.
    {
        Chunks c;
        c.Add("fmt ", Fmt(1, 1, 44100, 16, 2));
        c.Add("data", pcm);
        c.Add("smpl", Smpl(60, 0, {{0, 10, 5000}}));
        assert(ProbeBytes(c.Riff()).loop.mode == LoopMode::None);
        Chunks d;
        d.Add("fmt ", Fmt(1, 1, 44100, 16, 2));
        d.Add("data", pcm);
        d.Add("smpl", Smpl(60, 0, {}, 1000000));
        assert(ProbeBytes(d.Riff()).loop.mode == LoopMode::None);
    }
    // RIFX: the same, big-endian.
    {
        Bytes big;
        for (int i = 0; i < 400; ++i) Put16(big, static_cast<uint16_t>(i * 50 - 10000), true);
        Chunks c;
        c.Add("fmt ", Fmt(1, 2, 44100, 16, 4, true));
        c.Add("data", big);
        const Bytes file = c.Riff("RIFX", "WAVE", true);
        const Info info = ProbeBytes(file);
        assert(info.container == Container::Rifx && info.bigEndian && info.frames == 200);
        const std::vector<int16_t> got = LoadInt16(file);
        for (int i = 0; i < 400; ++i) assert(got[i] == static_cast<int16_t>(i * 50 - 10000));
    }
    // WAVE_FORMAT_EXTENSIBLE: 20 valid bits in 24, float in it, a SubFormat that is not one.
    {
        Bytes data;
        for (int i = 0; i < 30; ++i)
        {
            const int32_t v = (i - 15) * 4096 * 16;  // low 4 bits zero
            data.insert(data.end(), {uint8_t(v), uint8_t(v >> 8), uint8_t(v >> 16)});
        }
        Chunks c;
        c.Add("fmt ", Extensible(1, 48000, 24, 20, 4, 1));
        c.Add("data", data);
        const Info info = ProbeBytes(c.Riff());
        assert(info.bits == 20 && info.format == Format::S24 && info.channelMask == 4 && info.frames == 30);
        Chunks f;
        Bytes floats;
        for (int i = 0; i < 4; ++i) Put32(floats, 0x3F000000u);  // 0.5
        f.Add("fmt ", Extensible(2, 48000, 32, 32, 3, 3));
        f.Add("data", floats);
        assert(ProbeBytes(f.Riff()).codec == Codec::Float);
        assert(LoadInt16(f.Riff())[0] == 16384);
        Bytes bad = Extensible(1, 48000, 16, 16, 4, 1);
        bad[bad.size() - 1] ^= 1;
        Chunks g;
        g.Add("fmt ", bad);
        g.Add("data", pcm);
        ProbeBytes(g.Riff(), Error::Unsupported);
    }
    // Broken: refused with the right word, never a crash.
    auto expect = [&](Chunks c, Error error, const char* riff = "RIFF") { ProbeBytes(c.Riff(riff), error); };
    {
        Chunks c;
        c.Add("fmt ", Bytes(15, 0));
        c.Add("data", pcm);
        expect(c, Error::BadHeader);
    }
    {
        Chunks c;
        c.Add("fmt ", Fmt(1, 0, 44100, 16, 2));
        c.Add("data", pcm);
        expect(c, Error::BadFormat);  // no channels
    }
    {
        Chunks c;
        c.Add("fmt ", Fmt(1, 2, 0, 16, 4));
        c.Add("data", pcm);
        expect(c, Error::BadFormat);  // no rate
    }
    {
        Chunks c;
        c.Add("fmt ", Fmt(1, 2, 44100, 16, 6));
        c.Add("data", pcm);
        expect(c, Error::BadFormat);  // a frame that is not 2 x 16 bits
    }
    {
        Chunks c;
        c.Add("fmt ", Fmt(1, 40, 44100, 16, 80));
        c.Add("data", pcm);
        expect(c, Error::Unsupported);  // 40 channels
    }
    {
        Chunks c;
        c.Add("fmt ", Fmt(0x55, 2, 44100, 0, 1));
        c.Add("data", pcm);
        expect(c, Error::Unsupported);  // MP3 in a WAV
    }
    {
        Chunks c;
        c.Add("fmt ", Fmt(1, 2, 44100, 16, 4));
        c.Add("fmt ", Fmt(1, 2, 44100, 16, 4));
        c.Add("data", pcm);
        expect(c, Error::BadHeader);  // two fmt
    }
    {
        Chunks c;
        c.Add("fmt ", Fmt(1, 2, 44100, 16, 4));
        expect(c, Error::NoData);
        Chunks d;
        d.Add("data", pcm);
        expect(d, Error::BadHeader);  // no fmt
    }
    {
        Chunks c;
        c.Add("fmt ", Fmt(1, 2, 44100, 16, 4));
        c.Add("data", pcm, 100000);  // more than the file has
        expect(c, Error::Truncated);
        Chunks d;
        d.Add("fmt ", Fmt(1, 2, 44100, 16, 4));
        d.Add("data", Bytes(3, 0));  // less than a frame
        expect(d, Error::NoData);
    }
    {
        Chunks c;
        c.Add("fmt ", Fmt(1, 2, 44100, 16, 4));
        for (int i = 0; i < 300; ++i) c.Add("JUNK", Bytes(2, 0));
        c.Add("data", pcm);
        expect(c, Error::BadHeader);  // too many chunks
    }
    {
        Chunks c;
        c.Add("fmt ", Fmt(1, 2, 44100, 16, 4));
        c.Add("JUNK", Bytes(4, 0), 0x7FFFFFF0);  // a chunk past the file before the samples
        c.Add("data", pcm);
        expect(c, Error::Truncated);
    }
    {
        // A chunk cut off after the samples: the samples load.
        Chunks c;
        c.Add("fmt ", Fmt(1, 2, 44100, 16, 4));
        c.Add("data", pcm);
        c.Add("LIST", Bytes(4, 0), 5000);
        assert(LoadInt16(c.Riff()).size() == 400);
    }
    {
        // A RIFF size larger than the file, and one smaller than the samples: the file's own end counts.
        Chunks c;
        c.Add("fmt ", Fmt(1, 2, 44100, 16, 4));
        c.Add("data", pcm);
        assert(ProbeBytes(c.Riff("RIFF", "WAVE", false, 0x7FFFFFFF)).frames == 200);
        assert(ProbeBytes(c.Riff("RIFF", "WAVE", false, 40)).frames == 200);
    }
    {
        // ADPCM blocks that lie.
        Chunks c;
        Bytes extra;
        Put16(extra, 1017);
        c.Add("fmt ", Fmt(0x11, 2, 22050, 4, 1024, false, extra));
        Bytes block(1024, 0x11);
        block[2] = 200;  // a step index past 88
        c.Add("data", block);
        TestHeaps heaps;
        Sample sample;
        assert(LoadBytes(c.Riff(), sample, As(Type::Int16), heaps) == Error::Corrupt);
        assert(heaps.Outstanding() == 0);
        Chunks d;
        Bytes extra2;
        Put16(extra2, 5000);  // more frames than the block holds
        d.Add("fmt ", Fmt(0x11, 2, 22050, 4, 1024, false, extra2));
        d.Add("data", Bytes(1024, 0));
        expect(d, Error::BadFormat);
        Chunks e;
        Bytes ms;
        Put16(ms, 1012);
        Put16(ms, 7);
        const int16_t coefficients[7][2] = {{256, 0}, {512, -256}, {0, 0}, {192, 64}, {240, 0}, {460, -208}, {392, -232}};
        for (auto& k : coefficients)
        {
            Put16(ms, static_cast<uint16_t>(k[0]));
            Put16(ms, static_cast<uint16_t>(k[1]));
        }
        e.Add("fmt ", Fmt(2, 2, 22050, 4, 1024, false, ms));
        Bytes msBlock(1024, 0);
        msBlock[0] = 9;  // a predictor the file does not have
        e.Add("data", msBlock);
        assert(LoadBytes(e.Riff(), sample, As(Type::Int16), heaps) == Error::Corrupt);
        assert(heaps.Outstanding() == 0);
    }
    // AIFF: a fractional rate, an SSND offset, INST + MARK's sustain loop, markers; broken ones.
    {
        Bytes big;
        for (int i = 0; i < 400; ++i) Put16(big, static_cast<uint16_t>(i * 50 - 10000), true);
        Chunks c;
        c.Add("COMM", Comm(2, 200, 16, 22050));
        Bytes mark;
        Put16(mark, 2, true);
        Put16(mark, 1, true);
        Put32(mark, 20, true);
        mark.insert(mark.end(), {3, 'a', 'b', 'c'});
        Put16(mark, 2, true);
        Put32(mark, 150, true);
        mark.insert(mark.end(), {0, 0});
        c.Add("MARK", mark);
        Bytes inst{60, static_cast<uint8_t>(-5), 0, 127, 0, 127};
        Put16(inst, 0, true);  // gain
        Put16(inst, 1, true);  // sustain loop: forward
        Put16(inst, 1, true);
        Put16(inst, 2, true);
        Put16(inst, 0, true);  // release loop: none
        Put16(inst, 0, true);
        Put16(inst, 0, true);
        c.Add("INST", inst);
        c.Add("SSND", Ssnd(big, 6));
        const Bytes file = c.Riff("FORM", "AIFF", true);
        const Info info = ProbeBytes(file);
        assert(info.container == Container::Aiff && info.frames == 200 && info.sampleRate == 22050);
        assert(info.loop.mode == LoopMode::Forward && info.loop.start == 20 && info.loop.end == 150);
        assert(info.rootNote == 60 && info.pitchCents == 5 && info.markerCount == 2 && info.markers[1].frame == 150);
        const std::vector<int16_t> got = LoadInt16(file);
        for (int i = 0; i < 400; ++i) assert(got[i] == static_cast<int16_t>(i * 50 - 10000));

        Chunks bad;
        bad.Add("COMM", Comm(-2, 200, 16, 22050));
        bad.Add("SSND", Ssnd(big));
        ProbeBytes(bad.Riff("FORM", "AIFF", true), Error::BadFormat);
        Chunks shortSound;
        shortSound.Add("COMM", Comm(2, 5000, 16, 22050));
        shortSound.Add("SSND", Ssnd(big));
        ProbeBytes(shortSound.Riff("FORM", "AIFF", true), Error::Truncated);
        Chunks offset;
        offset.Add("COMM", Comm(2, 200, 16, 22050));
        Bytes ssnd = Ssnd(big);
        ssnd[1] = 0xFF;  // an offset past the chunk
        offset.Add("SSND", ssnd);
        ProbeBytes(offset.Riff("FORM", "AIFF", true), Error::BadHeader);
        Chunks mace;
        mace.Add("FVER", Bytes{0xA2, 0x80, 0x51, 0x40});
        mace.Add("COMM", Comm(1, 200, 16, 22050, "MAC3"));
        mace.Add("SSND", Ssnd(big));
        ProbeBytes(mace.Riff("FORM", "AIFC", true), Error::Unsupported);
        Chunks raw;
        raw.Add("COMM", Comm(1, 100, 8, 22050, "raw "));
        raw.Add("SSND", Ssnd(Bytes(100, 0x80)));
        assert(LoadInt16(raw.Riff("FORM", "AIFC", true))[50] == 0);
    }
    // Not audio, nearly audio.
    ProbeBytes(Bytes{}, Error::NotAudio);
    ProbeBytes(Bytes{'R', 'I'}, Error::NotAudio);
    ProbeBytes(Bytes{'R', 'I', 'F', 'F', 0, 0}, Error::Truncated);
    {
        Chunks c;
        c.Add("avih", Bytes(56, 0));
        ProbeBytes(c.Riff("RIFF", "AVI "), Error::NotAudio);
    }
    {
        Bytes text(200, 'x');
        ProbeBytes(text, Error::NotAudio);
        Bytes id3{'I', 'D', '3', 3, 0, 0, 0, 0, 0, 10};
        id3.resize(30, 0);
        ProbeBytes(id3, Error::NotAudio);  // a tag and nothing after it
        id3.resize(20);
        id3.resize(400, 'x');
        ProbeBytes(id3, Error::NotAudio);
        Bytes broken{'I', 'D', '3', 3, 0, 0, 0x80, 0, 0, 0};
        broken.resize(100, 0);
        ProbeBytes(broken, Error::BadHeader);
    }
    std::puts("built files: ok");
}

// Where the memory goes: each pool, its floor, the caller's buffer and allocator, the bounce block, and every
// allocation failing in turn.
void TestPools()
{
    const Bytes wav = ReadFixture("source16.wav");
    const std::size_t bytes = 2205 * 4;
    {
        TestHeaps heaps;
        Sample sample;
        assert(LoadBytes(wav, sample, As(Type::Int16), heaps) == Error::None);
        assert(sample.Where() == Pool::Psram && heaps.used[0] == bytes && sample.Bytes() == bytes);
        sample.Reset();
        heaps.total[0] = 0;  // no PSRAM: Any is internal RAM
        assert(LoadBytes(wav, sample, As(Type::Int16), heaps) == Error::None);
        assert(sample.Where() == Pool::Internal && heaps.used[1] == bytes);
        void* released = sample.Release();
        assert(!sample && heaps.Outstanding() == 1);
        heaps.Free(released);
    }
    {
        // The floors: PSRAM that would leave less than 256 KB, internal RAM less than 24 KB. Any never falls back to
        // internal RAM because PSRAM is full.
        TestHeaps heaps;
        heaps.total[0] = 256 * 1024 + bytes - 1;
        Sample sample;
        assert(LoadBytes(wav, sample, As(Type::Int16), heaps) == Error::NoMemory);
        LoadOptions options = As(Type::Int16);
        options.psramFloor = 0;
        assert(LoadBytes(wav, sample, options, heaps) == Error::None);
        sample.Reset();
        options.pool = Pool::Internal;
        heaps.total[1] = 24 * 1024 + bytes - 1;
        assert(LoadBytes(wav, sample, options, heaps) == Error::NoMemory);
        options.internalFloor = 1024;
        assert(LoadBytes(wav, sample, options, heaps) == Error::None);
        assert(sample.Where() == Pool::Internal);
        sample.Reset();
        assert(heaps.Outstanding() == 0);
    }
    {
        // The caller's buffer: exact, too small, unaligned. The caller's allocator.
        TestHeaps heaps;
        std::vector<uint32_t> buffer(bytes / 4 + 1);
        LoadOptions options = As(Type::Int16);
        options.pool = Pool::Buffer;
        options.buffer = buffer.data();
        options.bufferBytes = bytes;
        Sample sample;
        assert(LoadBytes(wav, sample, options, heaps) == Error::None);
        assert(sample.Data() == buffer.data() && sample.Where() == Pool::Buffer);
        sample.Reset();  // the buffer stays the caller's
        options.bufferBytes = bytes - 1;
        assert(LoadBytes(wav, sample, options, heaps) == Error::BufferTooSmall);
        options.bufferBytes = bytes;
        options.buffer = reinterpret_cast<uint8_t*>(buffer.data()) + 2;
        assert(LoadBytes(wav, sample, options, heaps) == Error::BadArgument);
        TestAllocator allocator;
        options.pool = Pool::Allocator;
        options.allocator = &allocator;
        assert(LoadBytes(wav, sample, options, heaps) == Error::None);
        assert(allocator.blocks.size() == 1 && sample.Where() == Pool::Allocator);
        sample.Reset();
        assert(allocator.blocks.empty());
        options.allocator = nullptr;
        assert(LoadBytes(wav, sample, options, heaps) == Error::BadArgument);
        assert(heaps.Outstanding() == 0);
    }
    {
        // The bounce block: taken from DMA-capable RAM for the call (a file, not a file in memory), given back; the
        // caller's own; 1 KB when 4 KB does not fit; none at all is NoMemory.
        TestHeaps heaps;
        FileLike file(wav);
        Sample sample;
        assert(Load(file, heaps, sample, As(Type::Int16)) == Error::None);
        assert(heaps.allocations[2] == 1 && heaps.used[2] == 0);
        // Whole sectors from sector boundaries (FatFs reads them straight into the block), but at the file's end.
        for (auto& read : file.log)
            assert(read.first % 512 == 0 && (read.second % 512 == 0 || read.first + read.second == wav.size()) && read.second <= kBounceBytes);
        sample.Reset();
        alignas(4) static uint8_t own[2048];
        LoadOptions options = As(Type::Int16);
        options.bounce = own;
        options.bounceBytes = sizeof(own);
        assert(Load(file, heaps, sample, options) == Error::None && heaps.allocations[2] == 1);
        sample.Reset();
        options.bounceBytes = 1000;  // less than 1 KB
        assert(Load(file, heaps, sample, options) == Error::BadArgument);
        options.bounce = own + 1;
        options.bounceBytes = 1536;
        assert(Load(file, heaps, sample, options) == Error::BadArgument);
        heaps.total[2] = 24 * 1024 + 2048;  // room for 1 KB above the floor, not for 4 KB
        file.log.clear();
        assert(Load(file, heaps, sample, As(Type::Int16)) == Error::None);
        for (auto& read : file.log) assert(read.second <= 1024);
        sample.Reset();
        heaps.total[2] = 1000;
        assert(Load(file, heaps, sample, As(Type::Int16)) == Error::NoMemory);
        assert(heaps.Outstanding() == 0);
    }
    {
        // The work pool: the decoders' memory where it is asked for.
        for (Pool pool : {Pool::Psram, Pool::Internal})
        {
            TestHeaps heaps;
            heaps.total[1] = 2u << 20;
            LoadOptions options = As(Type::Int16);
            options.workPool = pool;
            options.pool = Pool::Psram;
            Sample sample;
            const Bytes mp3 = ReadFixture("mp3-lame.mp3");
            assert(LoadBytes(mp3, sample, options, heaps) == Error::None);
            // The other heap has the sample (PSRAM) or nothing (internal RAM).
            assert(heaps.allocations[pool == Pool::Psram ? 1 : 0] == (pool == Pool::Psram ? 0u : 1u));
            assert(heaps.allocations[pool == Pool::Psram ? 0 : 1] >= 2);
            sample.Reset();
            assert(heaps.Outstanding() == 0);
        }
        TestHeaps heaps;
        TestAllocator allocator;
        LoadOptions options = As(Type::Int16);
        options.workPool = Pool::Allocator;
        options.allocator = &allocator;
        Sample sample;
        assert(LoadBytes(ReadFixture("vorbis.ogg"), sample, options, heaps, true) == Error::None);
        assert(allocator.blocks.empty() && heaps.Outstanding() == 1);
        allocator.limit = 1000;
        assert(LoadBytes(ReadFixture("vorbis.ogg"), sample, options, heaps, true) == Error::NoMemory);
        assert(allocator.blocks.empty() && heaps.Outstanding() == 0);
    }
    // Every allocation of every format failing in turn: NoMemory (or an error the decoder saw first), nothing left.
    for (const char* name : {"source16.wav", "ima.wav", "ms.wav", "ima4.aifc", "alaw.wav", "flac16.flac", "oggflac.oga", "mp3-lame.mp3",
                             "mp3-noxing.mp3", "vorbis.ogg"})
    {
        const Bytes file = ReadFixture(name);
        for (long failAt = 0;; ++failAt)
        {
            TestHeaps heaps;
            heaps.failAt = failAt;
            Sample sample;
            const Error error = LoadBytes(file, sample, As(Type::Int16), heaps, true);
            const bool reached = heaps.count > failAt;
            sample.Reset();
            assert(heaps.Outstanding() == 0);
            if (!reached)
            {
                assert(error == Error::None);
                break;
            }
            if (error == Error::None) continue;  // a decoder that took no for an answer and tried smaller
            if (error != Error::NoMemory && error != Error::Corrupt && error != Error::BadHeader)
            {
                std::fprintf(stderr, "%s, allocation %ld failing: %s\n", name, failAt, ErrorText(error));
                assert(false);
            }
        }
    }
    std::puts("pools: ok");
}

// Streams: anywhere, any length, the same as the whole load; past the end; sequential.
void TestStreams()
{
    const char* names[] = {"source16.wav", "ext24.wav", "six.wav", "f64.wav", "fl32.aifc", "pcm24.w64", "ima.wav", "ms.wav", "ima4.aifc",
                           "ulaw.aifc", "flac16.flac", "flac24.flac", "oggflac.oga", "mp3-lame.mp3", "mp3-noxing.mp3", "vorbis.ogg"};
    for (const char* name : names)
        for (int seekTable = 0; seekTable < 2; ++seekTable)
        {
            const Bytes bytes = ReadFixture(name);
            const std::vector<int16_t> whole = LoadInt16(bytes, Channels::Stereo);
            TestHeaps heaps;
            FileLike file(bytes);
            StreamOptions options;
            options.conversion = {Type::Int16, Channels::Stereo, 0};
            options.bounceBytes = 1024;
            options.mp3SeekPoints = seekTable ? 16 : 0;
            Stream stream;
            assert(stream.Open(file, heaps, options) == Error::None);
            assert(stream.IsOpen() && stream.FrameBytes() == 4);
            const uint32_t frames = stream.FileInfo().frames;
            assert(whole.size() == frames * 2u);
            if (std::strstr(name, "mp3") != nullptr) assert(stream.FileInfo().seeking == (seekTable ? Seeking::Search : Seeking::FromStart));
            const bool lossy = std::strstr(name, "mp3") != nullptr || std::strstr(name, "vorbis") != nullptr;
            // An MP3 started from a seek point decodes its first frames without what came before them.
            const int tolerance = (seekTable && std::strstr(name, "mp3") != nullptr) ? 2000 : (lossy ? 1 : 0);
            uint32_t seed = 99;
            std::vector<int16_t> buffer(4 * 1500);
            for (int round = 0; round < 60; ++round)
            {
                seed = seed * 1664525u + 1013904223u;
                const uint32_t at = seed % (frames + 20);
                const uint32_t count = 1 + (seed >> 16) % 1400;
                uint32_t got = 0;
                assert(stream.Read(at, buffer.data(), count, got) == Error::None);
                const uint32_t expected = at >= frames ? 0 : std::min(count, frames - at);
                assert(got == expected);
                for (uint32_t i = 0; i < got * 2; ++i)
                    if (std::abs(buffer[i] - whole[at * 2 + i]) > tolerance)
                    {
                        std::fprintf(stderr, "%s at %u: sample %u is %d, %d loaded\n", name, at, i, buffer[i], whole[at * 2 + i]);
                        assert(false);
                    }
                if (got > 0) assert(stream.Position() == at + got);
            }
            // From the start, in pieces.
            uint32_t got = 0;
            assert(stream.Read(0, buffer.data(), 7, got) == Error::None && got == 7);
            uint32_t done = 7;
            while (done < frames)
            {
                assert(stream.ReadNext(buffer.data(), 333, got) == Error::None);
                assert(got > 0);
                for (uint32_t i = 0; i < got * 2; ++i) assert(std::abs(buffer[i] - whole[done * 2 + i]) <= (lossy ? 1 : 0));
                done += got;
            }
            assert(stream.ReadNext(buffer.data(), 10, got) == Error::None && got == 0);
            Stream moved(std::move(stream));
            assert(!stream.IsOpen() && moved.IsOpen());
            moved.Close();
            assert(heaps.Outstanding() == 0);
        }
    // A stream that owns its source; one that is never opened; the card failing under it.
    {
        const Bytes bytes = ReadFixture("flac16.flac");
        TestHeaps heaps;
        Stream stream;
        uint32_t got = 0;
        int16_t frame[2];
        assert(stream.Read(0, frame, 1, got) == Error::BadArgument);
        assert(stream.Open(std::make_unique<MemorySource>(bytes.data(), bytes.size()), heaps) == Error::None);
        assert(stream.Read(100, frame, 1, got) == Error::None && got == 1);
        stream.Close();
        assert(heaps.Outstanding() == 0);
        FileLike file(bytes);
        assert(stream.Open(file, heaps) == Error::None);
        file.failFrom = 4000;
        std::vector<int16_t> buffer(2 * 2205);
        assert(stream.Read(0, buffer.data(), 2205, got) == Error::ReadFailed);
        stream.Close();
        assert(heaps.Outstanding() == 0);
    }
    std::puts("streams: ok");
}

// The transcoder: a PCM16 WAV with its data at 512, whole sectors written, the loop moved, progress, cancel, a full
// card.
Info ReadBack(const Bytes& wav, std::vector<int16_t>* samples = nullptr)
{
    Info info = ProbeBytes(wav);
    assert(info.container == Container::Wav && info.format == Format::S16 && info.dataOffset == kWavHeaderBytes);
    if (samples != nullptr) *samples = LoadInt16(wav);
    return info;
}

void TestTranscode()
{
    for (const char* name : {"source24.wav", "ima.wav", "ms.wav", "ima4.aifc", "alaw.wav", "flac16.flac", "flac24.flac", "oggflac.oga", "mp3-lame.mp3",
                             "mp3-noxing.mp3", "vorbis.ogg", "six.wav", "f64.wav", "aiff24.aiff"})
        for (Channels mode : {Channels::Keep, Channels::Mono, Channels::Stereo, Channels::Pick})
        {
            const Bytes bytes = ReadFixture(name);
            TestHeaps heaps;
            FileLike file(bytes);
            MemoryWriter writer;
            TranscodeOptions options;
            const uint16_t pick = ProbeBytes(bytes).channels > 1 ? 1 : 0;
            options.channels = mode;
            options.pick = pick;
            options.bounceBytes = 1536;
            struct Seen {
                uint32_t calls = 0;
                uint32_t last = 0;
                uint32_t total = 0;
            } seen;
            options.context = &seen;
            options.progress = [](void* context, uint32_t done, uint32_t total) {
                auto* s = static_cast<Seen*>(context);
                assert(done >= s->last && done <= total);
                s->calls++;
                s->last = done;
                s->total = total;
                return true;
            };
            TranscodeResult result;
            const Error error = Transcode(file, writer, heaps, options, &result);
            if (error != Error::None) std::fprintf(stderr, "%s: %s\n", name, ErrorText(error));
            assert(error == Error::None);
            assert(heaps.Outstanding() == 0);
            assert(result.bytes == writer.bytes.size() && seen.calls > 0 && seen.last == result.frames);
            // Every write but the header's and the last one: whole sectors at sector offsets.
            for (std::size_t i = 1; i + 2 < writer.writes.size(); ++i)
                assert(writer.writes[i].first % 512 == 0 && writer.writes[i].second % 512 == 0);
            std::vector<int16_t> samples;
            const Info info = ReadBack(writer.bytes, &samples);
            assert(info.frames == result.frames && info.channels == result.channels);
            assert(info.sampleRate == result.source.sampleRate);
            const std::vector<int16_t> expected = LoadInt16(bytes, mode, false, pick);
            assert(samples == expected);
            assert(info.loop.mode == result.source.loop.mode && info.loop.start == result.source.loop.start && info.loop.end == result.source.loop.end);
        }
    // A part: the loop moved to it, or dropped when it does not fit; the root note kept.
    {
        Chunks c;
        Bytes pcm;
        for (int i = 0; i < 1000; ++i) Put16(pcm, static_cast<uint16_t>(i));
        c.Add("fmt ", Fmt(1, 1, 32000, 16, 2));
        c.Add("data", pcm);
        c.Add("smpl", Smpl(57, 0x40000000u, {{0, 300, 699}}));
        const Bytes wav = c.Riff();
        TestHeaps heaps;
        MemorySource source(wav.data(), wav.size());
        for (uint32_t first : {0u, 100u, 400u})
        {
            MemoryWriter writer;
            TranscodeOptions options;
            options.firstFrame = first;
            options.frameCount = 600;
            TranscodeResult result;
            assert(Transcode(source, writer, heaps, options, &result) == Error::None);
            std::vector<int16_t> samples;
            const Info info = ReadBack(writer.bytes, &samples);
            assert(info.frames == std::min(600u, 1000 - first) && samples[0] == static_cast<int16_t>(first));
            assert(info.rootNote == 57 && info.pitchCents == 25);
            if (first != 100) assert(info.loop.mode == LoopMode::None);  // the loop is not all in the part
            else assert(info.loop.mode == LoopMode::Forward && info.loop.start == 300 - first && info.loop.end == 700 - first);
        }
        MemoryWriter writer;
        TranscodeOptions options;
        options.firstFrame = 1000;
        assert(Transcode(source, writer, heaps, options) == Error::BadArgument);
        assert(heaps.Outstanding() == 0);
    }
    // Cancelled after the first block; a card that fills up; a file that ends early.
    {
        const Bytes bytes = ReadFixture("flac16.flac");
        TestHeaps heaps;
        MemorySource source(bytes.data(), bytes.size());
        MemoryWriter writer;
        TranscodeOptions options;
        options.progress = [](void*, uint32_t, uint32_t) { return false; };
        assert(Transcode(source, writer, heaps, options) == Error::Cancelled);
        MemoryWriter full;
        full.failFrom = 3000;
        assert(Transcode(source, full, heaps) == Error::WriteFailed);
        const Bytes cut(bytes.begin(), bytes.begin() + 9000);
        MemorySource shorter(cut.data(), cut.size());
        MemoryWriter writer2;
        assert(Transcode(shorter, writer2, heaps) == Error::Truncated);
        assert(heaps.Outstanding() == 0);
    }
    // The header's pitch: every note and fraction comes back as it went.
    for (int note : {0, 1, 60, 127})
        for (int cents = -50; cents < 100; cents += 7)
        {
            uint8_t header[kWavHeaderBytes];
            Loop loop{LoopMode::Backward, 2, 9, 4};
            MakeWavHeader(header, 10, 1, 44100, loop, static_cast<uint8_t>(note), static_cast<int8_t>(cents));
            Bytes wav(header, header + kWavHeaderBytes);
            wav.resize(kWavHeaderBytes + 20, 0);
            const Info info = ProbeBytes(wav);
            int wantNote = note, wantCents = cents;
            if (cents < 0 && note > 0)
            {
                wantNote = note - 1;
                wantCents = cents + 100;
            }
            else if (cents < 0)
                wantCents = 0;
            assert(info.rootNote == wantNote && info.pitchCents == wantCents);
            assert(info.loop.mode == LoopMode::Backward && info.loop.start == 2 && info.loop.end == 9 && info.loop.playCount == 4);
        }
    std::puts("transcode: ok");
}

// Malformed files: every truncation of every fixture, and random damage. Nothing may crash, leak or read out of
// bounds (the sanitizer build); a lossless file cut short is never "ok".
void TestDamage()
{
    const char* names[] = {"ext24.wav", "six.wav", "u8.wav", "f64.wav", "rf64.wav", "pcm24.w64", "aiff16.aiff", "sowt.aifc", "fl64.aifc", "ima.wav", "ms.wav",
                           "ima4.aifc", "alaw.wav", "ulaw.aifc", "flac16.flac", "flac-nolength.flac", "oggflac.oga", "mp3-lame.mp3", "mp3-noxing.mp3",
                           "vorbis.ogg", "opus.opus"};
    std::vector<int16_t> buffer(2 * 3000);
    for (const char* name : names)
    {
        const Bytes whole = ReadFixture(name);
        const bool lossy = std::strstr(name, "mp3") != nullptr || std::strstr(name, "vorbis") != nullptr || std::strstr(name, "opus") != nullptr;
        const std::size_t step = whole.size() > 6000 ? 7 : 1;
        for (std::size_t length = 0; length < whole.size(); length += step)
        {
            const Bytes cut(whole.begin(), whole.begin() + static_cast<long>(length));
            TestHeaps heaps;
            Sample sample;
            const Error error = LoadBytes(cut, sample, As(Type::Int16, Channels::Stereo), heaps, length % 2 == 0);
            if (!lossy && error == Error::None)
            {
                std::fprintf(stderr, "%s cut to %zu bytes loaded\n", name, length);
                assert(false);
            }
            sample.Reset();
            assert(heaps.Outstanding() == 0);
        }
        uint32_t seed = 7;
        for (int round = 0; round < 150; ++round)
        {
            Bytes damaged = whole;
            seed = seed * 1103515245u + 12345u;
            const int flips = 1 + static_cast<int>(seed >> 28);
            for (int i = 0; i < flips; ++i)
            {
                seed = seed * 1103515245u + 12345u;
                // Mostly the headers, where the decisions are.
                const std::size_t at = (round % 2 == 0 ? (seed >> 8) % std::min<std::size_t>(damaged.size(), 600) : (seed >> 8) % damaged.size());
                damaged[at] ^= static_cast<uint8_t>(1u << (seed & 7));
                if (round % 5 == 0) damaged[at] = static_cast<uint8_t>(seed >> 3);
            }
            TestHeaps heaps;
            Sample sample;
            LoadBytes(damaged, sample, As(Type::Int16, Channels::Mono), heaps, round % 3 == 0);
            sample.Reset();
            FileLike file(damaged);
            Stream stream;
            if (stream.Open(file, heaps) == Error::None)
            {
                const uint32_t frames = stream.FileInfo().frames;
                std::vector<uint8_t> out(stream.FrameBytes() * 600);
                for (uint32_t at : {0u, frames / 2, frames > 10 ? frames - 10 : 0u})
                {
                    uint32_t got = 0;
                    stream.Read(at, out.data(), 600, got);
                    assert(got <= 600);
                }
                stream.Close();
            }
            MemoryWriter writer;
            MemorySource source(damaged.data(), damaged.size());
            Transcode(source, writer, heaps);
            assert(heaps.Outstanding() == 0);
        }
    }
    std::puts("damaged files: ok");
}

void TestReadFailures()
{
    for (const char* name : {"source16.wav", "ima.wav", "flac16.flac", "mp3-lame.mp3", "vorbis.ogg", "aiff16.aiff"})
    {
        const Bytes bytes = ReadFixture(name);
        for (uint64_t failFrom : {0ull, 600ull, 2000ull, 5000ull})
        {
            if (failFrom >= bytes.size()) continue;
            TestHeaps heaps;
            FileLike file(bytes);
            file.failFrom = failFrom;
            Sample sample;
            const Error error = Load(file, heaps, sample, As(Type::Int16));
            if (error != Error::ReadFailed) std::fprintf(stderr, "%s failing from %llu: %s\n", name, static_cast<unsigned long long>(failFrom), ErrorText(error));
            assert(error == Error::ReadFailed);
            assert(heaps.Outstanding() == 0);
        }
    }
    std::puts("read failures: ok");
}

// The calling task's stack: each format refused below what it needs, with nothing left allocated.
void TestStack()
{
    namespace In = CardenzaHAL::Sample::Internal;
    struct Case {
        const char* name;
        std::size_t open;    // the opener's own need
        std::size_t decode;  // its decoder's
    };
    const Case cases[] = {{"source16.wav", In::kStackOpenRiff, In::kStackDecodePcm},  {"aiff16.aiff", In::kStackOpenRiff, In::kStackDecodePcm},
                          {"ulaw.wav", In::kStackOpenRiff, In::kStackDecodePcm},      {"ima.wav", In::kStackOpenRiff, In::kStackDecodeAdpcm},
                          {"ima4.aifc", In::kStackOpenRiff, In::kStackDecodeAdpcm},   {"flac16.flac", In::kStackOpenFlac, In::kStackDecodeFlac},
                          {"oggflac.oga", In::kStackOpenFlac, In::kStackDecodeFlac},  {"mp3-lame.mp3", In::kStackOpenMp3, In::kStackDecodeMp3},
                          {"vorbis.ogg", In::kStackOpenVorbis, In::kStackDecodeVorbis}};
    for (const Case& c : cases)
    {
        const Bytes bytes = ReadFixture(c.name);
        const std::size_t enough = std::max({In::kStackDetect, c.open, c.decode});
        TestHeaps heaps;
        Sample sample;
        heaps.stackLeft = 1000;
        assert(LoadBytes(bytes, sample, As(Type::Int16), heaps) == Error::StackTooSmall);
        MemorySource memory(bytes.data(), bytes.size());
        Info info;
        assert(Probe(memory, heaps, info) == Error::StackTooSmall);
        heaps.stackLeft = enough - 1;
        const Error refused = LoadBytes(bytes, sample, As(Type::Int16), heaps, true);
        if (refused != Error::StackTooSmall) std::fprintf(stderr, "%s with %zu bytes of stack: %s\n", c.name, enough - 1, ErrorText(refused));
        assert(refused == Error::StackTooSmall);
        assert(heaps.Outstanding() == 0);
        heaps.stackLeft = enough;
        assert(LoadBytes(bytes, sample, As(Type::Int16), heaps, true) == Error::None);
        sample.Reset();
        // An open stream asks again on each read, for its decoder's need.
        FileLike file(bytes);
        Stream stream;
        assert(stream.Open(file, heaps) == Error::None);
        int16_t frames[64];
        uint32_t got = 0;
        heaps.stackLeft = c.decode - 1;
        assert(stream.Read(10, frames, 8, got) == Error::StackTooSmall && got == 0);
        heaps.stackLeft = c.decode;
        assert(stream.Read(10, frames, 8, got) == Error::None && got == 8);
        stream.Close();
        assert(heaps.Outstanding() == 0);
    }
    assert(std::strcmp(ErrorText(Error::StackTooSmall), "task stack too small") == 0);
    std::puts("stack: ok");
}

#ifndef _MSC_VER
void TestFiles()
{
    const std::string path = g_fixtures + "/flac16.flac";
    FileSource file;
    assert(file.Open(path.c_str()) == Error::None && file.Size() == ReadFixture("flac16.flac").size());
    TestHeaps heaps;
    Sample sample;
    assert(Load(file, heaps, sample, As(Type::Int16)) == Error::None);
    const std::vector<int32_t> s16 = SourceSamples("source16.wav", 2);
    for (std::size_t i = 0; i < s16.size(); ++i) assert(sample.Int16()[i] == s16[i]);
    sample.Reset();
    FileSource missing;
    assert(missing.Open((g_fixtures + "/none.wav").c_str()) == Error::OpenFailed);
    assert(missing.Open(g_fixtures.c_str()) == Error::OpenFailed);  // a folder

    // A file written through FileWriter and read back.
    char name[] = "/tmp/cardenza-sample-XXXXXX";
    const int fd = mkstemp(name);
    assert(fd >= 0);
    close(fd);
    FileWriter writer;
    assert(writer.Create(name) == Error::None);
    FileSource source;
    assert(source.Open(path.c_str()) == Error::None);
    TranscodeResult result;
    assert(Transcode(source, writer, heaps, {}, &result) == Error::None);
    assert(writer.Sync() && writer.Close());
    FileSource back;
    assert(back.Open(name) == Error::None && back.Size() == result.bytes);
    Info info;
    assert(Probe(back, heaps, info) == Error::None && info.frames == 2205 && info.loop.start == 100);
    unlink(name);
    assert(heaps.Outstanding() == 0);
    std::puts("files: ok");
}
#endif

// A build with the decoders turned off (CONFIG_CARDENZA_HAL_SAMPLE_FLAC / MP3 / VORBIS = 0): their files are known and
// refused, everything else works as before.
void TestWithoutDecoders()
{
    struct Case {
        const char* name;
        Container container;
        Codec codec;
    };
    const Case cases[] = {{"flac16.flac", Container::Flac, Codec::Flac}, {"oggflac.oga", Container::OggFlac, Codec::Flac},
                          {"mp3-lame.mp3", Container::Mp3, Codec::Mp3}, {"mp3-noxing.mp3", Container::Mp3, Codec::Mp3},
                          {"vorbis.ogg", Container::OggVorbis, Codec::Vorbis}};
    for (const Case& c : cases)
    {
        const Info info = ProbeBytes(ReadFixture(c.name), Error::Unsupported);
        assert(info.container == c.container && info.codec == c.codec);
    }
    std::puts("without decoders: ok");
}

}  // namespace

int main(int argc, char** argv)
{
    if (argc < 2)
    {
        std::fprintf(stderr, "usage: CardenzaSampleTests <tests/sample_fixtures>\n");
        return 2;
    }
    g_fixtures = argv[1];
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    TestNames();
    TestPcmContainers();
    TestCodecsAgainstReferences();
#ifdef CARDENZA_SAMPLE_TEST_NO_DECODERS
    TestConversions();
    TestBuiltFiles();
    TestWithoutDecoders();
    std::puts("sample tests without decoders: ok");
    return 0;
#endif
    TestFlac();
    TestLossy();
    TestConversions();
    TestBuiltFiles();
    TestPools();
    TestStreams();
    TestTranscode();
    TestReadFailures();
    TestStack();
#ifndef _MSC_VER
    TestFiles();
#endif
    TestDamage();
    std::puts("sample tests: ok");
    return 0;
}

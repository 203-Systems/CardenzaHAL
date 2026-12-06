// What decoded samples become: the format and channels a firmware asked for (Conversion). Pure (no ESP-IDF).
//
// Integers go through a 32-bit sample with the file's bits at the top (so 8, 16, 24 and 32 bits are one path), floats
// through float. Narrowing rounds to nearest and clamps; a float is clamped to -1..1 and NaN is silence. Mono is the
// channels' mean. The common cases (the file's own samples kept, 16-bit to 16-bit) are copies or short loops.

#include <cstring>

#include "sample/internal/decoding.h"

namespace CardenzaHAL::Sample::Internal {

namespace {

bool IsFloat(Format format) { return format == Format::F32 || format == Format::F64; }

float FloatBits(uint32_t bits)
{
    float value;
    __builtin_memcpy(&value, &bits, sizeof(value));
    return value;
}

double DoubleBits(uint64_t bits)
{
    double value;
    __builtin_memcpy(&value, &bits, sizeof(value));
    return value;
}

int32_t FloatToInt(float value)
{
    if (!(value == value)) return 0;  // NaN
    if (value >= 1.0f) return INT32_MAX;
    if (value <= -1.0f) return INT32_MIN;
    return static_cast<int32_t>(value * 2147483648.0f);
}

constexpr float kIntToFloat = 1.0f / 2147483648.0f;

// One sample at `p` as a 32-bit integer with its bits at the top.
using ReadInt = int32_t (*)(const uint8_t* p);
int32_t IntU8(const uint8_t* p) { return (static_cast<int32_t>(p[0]) - 128) * 16777216; }
int32_t IntS8(const uint8_t* p) { return static_cast<int8_t>(p[0]) * 16777216; }
int32_t IntS16Le(const uint8_t* p) { return static_cast<int16_t>(Le16(p)) * 65536; }
int32_t IntS16Be(const uint8_t* p) { return static_cast<int16_t>(Be16(p)) * 65536; }
int32_t IntS24Le(const uint8_t* p)
{
    return static_cast<int32_t>((static_cast<uint32_t>(p[0]) << 8) | (static_cast<uint32_t>(p[1]) << 16) | (static_cast<uint32_t>(p[2]) << 24));
}
int32_t IntS24Be(const uint8_t* p)
{
    return static_cast<int32_t>((static_cast<uint32_t>(p[2]) << 8) | (static_cast<uint32_t>(p[1]) << 16) | (static_cast<uint32_t>(p[0]) << 24));
}
int32_t IntS32Le(const uint8_t* p) { return static_cast<int32_t>(Le32(p)); }
int32_t IntS32Be(const uint8_t* p) { return static_cast<int32_t>(Be32(p)); }
int32_t IntF32Le(const uint8_t* p) { return FloatToInt(FloatBits(Le32(p))); }
int32_t IntF32Be(const uint8_t* p) { return FloatToInt(FloatBits(Be32(p))); }
int32_t IntF64Le(const uint8_t* p) { return FloatToInt(static_cast<float>(DoubleBits(Le64(p)))); }
int32_t IntF64Be(const uint8_t* p)
{
    return FloatToInt(static_cast<float>(DoubleBits((static_cast<uint64_t>(Be32(p)) << 32) | Be32(p + 4))));
}

using ReadFloat = float (*)(const uint8_t* p);
float FloatU8(const uint8_t* p) { return static_cast<float>(IntU8(p)) * kIntToFloat; }
float FloatS8(const uint8_t* p) { return static_cast<float>(IntS8(p)) * kIntToFloat; }
float FloatS16Le(const uint8_t* p) { return static_cast<float>(static_cast<int16_t>(Le16(p))) * (1.0f / 32768.0f); }
float FloatS16Be(const uint8_t* p) { return static_cast<float>(static_cast<int16_t>(Be16(p))) * (1.0f / 32768.0f); }
float FloatS24Le(const uint8_t* p) { return static_cast<float>(IntS24Le(p)) * kIntToFloat; }
float FloatS24Be(const uint8_t* p) { return static_cast<float>(IntS24Be(p)) * kIntToFloat; }
float FloatS32Le(const uint8_t* p) { return static_cast<float>(IntS32Le(p)) * kIntToFloat; }
float FloatS32Be(const uint8_t* p) { return static_cast<float>(IntS32Be(p)) * kIntToFloat; }
float CleanFloat(float value) { return value == value ? value : 0.0f; }
float FloatF32Le(const uint8_t* p) { return CleanFloat(FloatBits(Le32(p))); }
float FloatF32Be(const uint8_t* p) { return CleanFloat(FloatBits(Be32(p))); }
float FloatF64Le(const uint8_t* p) { return CleanFloat(static_cast<float>(DoubleBits(Le64(p)))); }
float FloatF64Be(const uint8_t* p)
{
    return CleanFloat(static_cast<float>(DoubleBits((static_cast<uint64_t>(Be32(p)) << 32) | Be32(p + 4))));
}

ReadInt IntReader(Format format, bool big)
{
    switch (format)
    {
    case Format::U8: return IntU8;
    case Format::S8: return IntS8;
    case Format::S16: return big ? IntS16Be : IntS16Le;
    case Format::S24: return big ? IntS24Be : IntS24Le;
    case Format::S32: return big ? IntS32Be : IntS32Le;
    case Format::F32: return big ? IntF32Be : IntF32Le;
    default: return big ? IntF64Be : IntF64Le;
    }
}

ReadFloat FloatReader(Format format, bool big)
{
    switch (format)
    {
    case Format::U8: return FloatU8;
    case Format::S8: return FloatS8;
    case Format::S16: return big ? FloatS16Be : FloatS16Le;
    case Format::S24: return big ? FloatS24Be : FloatS24Le;
    case Format::S32: return big ? FloatS32Be : FloatS32Le;
    case Format::F32: return big ? FloatF32Be : FloatF32Le;
    default: return big ? FloatF64Be : FloatF64Le;
    }
}

// The top `bits` of a 32-bit sample, rounded to nearest and clamped.
int32_t Narrow(int32_t value, unsigned bits)
{
    const unsigned shift = 32 - bits;
    const int32_t half = static_cast<int32_t>(1u << (shift - 1));
    if (value > INT32_MAX - half) return static_cast<int32_t>((1u << (bits - 1)) - 1);
    return (value + half) >> shift;
}

void PutInt(uint8_t* p, Format format, int32_t value)
{
    switch (format)
    {
    case Format::U8: p[0] = static_cast<uint8_t>(Narrow(value, 8) + 128); break;
    case Format::S8: p[0] = static_cast<uint8_t>(static_cast<int8_t>(Narrow(value, 8))); break;
    case Format::S16:
    {
        const int16_t v = static_cast<int16_t>(Narrow(value, 16));
        __builtin_memcpy(p, &v, 2);
        break;
    }
    case Format::S24:
    {
        const uint32_t v = static_cast<uint32_t>(Narrow(value, 24));
        p[0] = static_cast<uint8_t>(v);
        p[1] = static_cast<uint8_t>(v >> 8);
        p[2] = static_cast<uint8_t>(v >> 16);
        break;
    }
    default: __builtin_memcpy(p, &value, 4); break;
    }
}

void PutFloat(uint8_t* p, Format format, float value)
{
    if (format == Format::F32) __builtin_memcpy(p, &value, 4);
    else
    {
        const double d = value;
        __builtin_memcpy(p, &d, 8);
    }
}

}  // namespace

Plan MakePlan(const Info& info, const Conversion& conversion, Format chunkFormat, bool chunkBigEndian)
{
    Plan plan;
    plan.in = chunkFormat;
    plan.bigEndian = chunkBigEndian && FormatBytes(chunkFormat) > 1;
    plan.channels = info.channels;
    plan.out = OutputFormat(info, conversion);
    plan.outChannels = OutputChannels(info, conversion);
    plan.mode = conversion.channels;
    plan.pick = conversion.pick;
    if ((plan.mode == Channels::Mono && plan.channels == 1) || (plan.mode == Channels::Stereo && plan.channels == 2) ||
        (plan.mode == Channels::Pick && plan.channels == 1))
        plan.mode = Channels::Keep;
    return plan;
}

void Convert(const Plan& plan, const uint8_t* in, uint32_t frames, uint8_t* out)
{
    const std::size_t inBytes = FormatBytes(plan.in);
    const std::size_t inFrame = inBytes * plan.channels;
    const std::size_t outBytes = FormatBytes(plan.out);
    const std::size_t outFrame = outBytes * plan.outChannels;
    if (frames == 0) return;

    // The file's own samples: a copy.
    if (plan.mode == Channels::Keep && plan.in == plan.out && !plan.bigEndian)
    {
        std::memcpy(out, in, static_cast<std::size_t>(frames) * inFrame);
        return;
    }
    // 16-bit to 16-bit.
    if (plan.in == Format::S16 && plan.out == Format::S16 && !plan.bigEndian)
    {
        const uint16_t channels = plan.channels;
        auto read = [in](std::size_t i) {
            int16_t v;
            __builtin_memcpy(&v, in + 2 * i, 2);
            return static_cast<int32_t>(v);
        };
        auto write = [out](std::size_t i, int32_t v) {
            const int16_t s = static_cast<int16_t>(v);
            __builtin_memcpy(out + 2 * i, &s, 2);
        };
        if (plan.mode == Channels::Mono && channels == 2)
        {
            for (uint32_t f = 0; f < frames; ++f) write(f, (read(2 * f) + read(2 * f + 1) + 1) >> 1);
            return;
        }
        if (plan.mode == Channels::Stereo)
        {
            for (uint32_t f = 0; f < frames; ++f)
            {
                const std::size_t base = static_cast<std::size_t>(f) * channels;
                write(2 * f, read(base));
                write(2 * f + 1, read(channels == 1 ? base : base + 1));
            }
            return;
        }
        if (plan.mode == Channels::Pick)
        {
            for (uint32_t f = 0; f < frames; ++f) write(f, read(static_cast<std::size_t>(f) * channels + plan.pick));
            return;
        }
    }

    // Everything else, a sample at a time.
    const uint16_t channels = plan.channels;
    if (IsFloat(plan.out))
    {
        const ReadFloat read = FloatReader(plan.in, plan.bigEndian);
        const float inverse = 1.0f / static_cast<float>(channels);
        for (uint32_t f = 0; f < frames; ++f, in += inFrame, out += outFrame)
        {
            switch (plan.mode)
            {
            case Channels::Keep:
                for (uint16_t c = 0; c < channels; ++c) PutFloat(out + c * outBytes, plan.out, read(in + c * inBytes));
                break;
            case Channels::Mono:
            {
                float sum = 0.0f;
                for (uint16_t c = 0; c < channels; ++c) sum += read(in + c * inBytes);
                PutFloat(out, plan.out, sum * inverse);
                break;
            }
            case Channels::Stereo:
                PutFloat(out, plan.out, read(in));
                PutFloat(out + outBytes, plan.out, read(in + (channels > 1 ? inBytes : 0)));
                break;
            case Channels::Pick:
                PutFloat(out, plan.out, read(in + plan.pick * inBytes));
                break;
            }
        }
        return;
    }
    const ReadInt read = IntReader(plan.in, plan.bigEndian);
    // The mean of up to 32 channels: each sample's top 27 bits summed (no overflow), times 2^32 / n, shifted back.
    const uint32_t reciprocal = channels > 1 ? static_cast<uint32_t>((static_cast<uint64_t>(1) << 32) / channels) : 0;
    for (uint32_t f = 0; f < frames; ++f, in += inFrame, out += outFrame)
    {
        switch (plan.mode)
        {
        case Channels::Keep:
            for (uint16_t c = 0; c < channels; ++c) PutInt(out + c * outBytes, plan.out, read(in + c * inBytes));
            break;
        case Channels::Mono:
        {
            int32_t sum = 0;
            for (uint16_t c = 0; c < channels; ++c) sum += read(in + c * inBytes) >> 5;
            PutInt(out, plan.out, static_cast<int32_t>((static_cast<int64_t>(sum) * reciprocal) >> 27));
            break;
        }
        case Channels::Stereo:
            PutInt(out, plan.out, read(in));
            PutInt(out + outBytes, plan.out, read(in + (channels > 1 ? inBytes : 0)));
            break;
        case Channels::Pick:
            PutInt(out, plan.out, read(in + plan.pick * inBytes));
            break;
        }
    }
}

}  // namespace CardenzaHAL::Sample::Internal

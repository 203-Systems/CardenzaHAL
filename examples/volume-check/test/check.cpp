// volume-check's pure code on the computer: the music rendered to a WAV (its level measured: RMS and peak as the
// firmware states them, nothing clipped), and the screen drawn into PNGs (no character the font lacks).
//   volume_check_test <folder>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "canvas.h"
#include "font.h"
#include "music.h"
#include "screen.h"

using namespace VolumeCheck;

namespace {

uint32_t Crc(const uint8_t* data, std::size_t size, uint32_t crc = 0xFFFFFFFFu)
{
    for (std::size_t index = 0; index < size; ++index)
    {
        crc ^= data[index];
        for (int bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return crc;
}

void Be32(std::vector<uint8_t>& out, uint32_t value)
{
    for (int shift = 24; shift >= 0; shift -= 8) out.push_back(static_cast<uint8_t>(value >> shift));
}

void Chunk(std::vector<uint8_t>& png, const char* type, const std::vector<uint8_t>& data)
{
    Be32(png, static_cast<uint32_t>(data.size()));
    std::vector<uint8_t> body(type, type + 4);
    body.insert(body.end(), data.begin(), data.end());
    png.insert(png.end(), body.begin(), body.end());
    Be32(png, Crc(body.data(), body.size()) ^ 0xFFFFFFFFu);
}

// An RGB PNG of the frame, its pixels widened from RGB565; the image data in stored (uncompressed) deflate blocks.
bool WritePng(const std::string& path, const uint16_t* frame)
{
    std::vector<uint8_t> raw;
    for (int y = 0; y < kHeight; ++y)
    {
        raw.push_back(0);
        for (int x = 0; x < kWidth; ++x)
        {
            const uint16_t pixel = frame[y * kWidth + x];
            const int r = pixel >> 11, g = pixel >> 5 & 0x3F, b = pixel & 0x1F;
            raw.push_back(static_cast<uint8_t>(r << 3 | r >> 2));
            raw.push_back(static_cast<uint8_t>(g << 2 | g >> 4));
            raw.push_back(static_cast<uint8_t>(b << 3 | b >> 2));
        }
    }
    std::vector<uint8_t> z = {0x78, 0x01};
    for (std::size_t at = 0; at < raw.size(); at += 65535)
    {
        const std::size_t length = std::min<std::size_t>(65535, raw.size() - at);
        z.push_back(at + length == raw.size() ? 1 : 0);
        z.push_back(static_cast<uint8_t>(length));
        z.push_back(static_cast<uint8_t>(length >> 8));
        z.push_back(static_cast<uint8_t>(~length));
        z.push_back(static_cast<uint8_t>(~length >> 8));
        z.insert(z.end(), raw.begin() + at, raw.begin() + at + length);
    }
    uint32_t a = 1, b = 0;
    for (uint8_t byte : raw)
    {
        a = (a + byte) % 65521;
        b = (b + a) % 65521;
    }
    Be32(z, b << 16 | a);
    std::vector<uint8_t> png = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    std::vector<uint8_t> header;
    Be32(header, kWidth);
    Be32(header, kHeight);
    header.insert(header.end(), {8, 2, 0, 0, 0});
    Chunk(png, "IHDR", header);
    Chunk(png, "IDAT", z);
    Chunk(png, "IEND", {});
    FILE* file = std::fopen(path.c_str(), "wb");
    if (file == nullptr) return false;
    const bool written = std::fwrite(png.data(), 1, png.size(), file) == png.size();
    return std::fclose(file) == 0 && written;
}

bool WriteWav(const std::string& path, const std::vector<int16_t>& samples)
{
    FILE* file = std::fopen(path.c_str(), "wb");
    if (file == nullptr) return false;
    auto u32 = [&](uint32_t v) { std::fwrite(&v, 4, 1, file); };
    auto u16 = [&](uint16_t v) { std::fwrite(&v, 2, 1, file); };
    const uint32_t bytes = static_cast<uint32_t>(samples.size() * 2);
    std::fwrite("RIFF", 1, 4, file); u32(36 + bytes); std::fwrite("WAVEfmt ", 1, 8, file);
    u32(16); u16(1); u16(1); u32(kSampleRate); u32(kSampleRate * 2); u16(2); u16(16);
    std::fwrite("data", 1, 4, file); u32(bytes);
    std::fwrite(samples.data(), 2, samples.size(), file);
    return std::fclose(file) == 0;
}

}  // namespace

int main(int argc, char** argv)
{
    const std::string folder = argc > 1 ? argv[1] : ".";
    int failures = 0;

    static Music music;
    music.Normalize();
    std::vector<int16_t> samples(kLoopFrames * 2);
    music.Render(samples.data(), static_cast<int>(samples.size()));
    double squares = 0;
    int peak = 0;
    for (std::size_t index = kLoopFrames; index < samples.size(); ++index)  // the second loop: steady state
    {
        squares += static_cast<double>(samples[index]) * samples[index];
        peak = std::max(peak, std::abs(static_cast<int>(samples[index])));
    }
    const double rms = 20.0 * std::log10(std::sqrt(squares / kLoopFrames) / 32768.0);
    const double peakDb = 20.0 * std::log10(peak / 32768.0);
    std::printf("music: rms %.2f dBFS (stated %.1f), peak %.2f dBFS (stated %.1f, ceiling %.1f)\n", rms,
                static_cast<double>(music.RmsDbfs()), peakDb, static_cast<double>(music.PeakDbfs()), static_cast<double>(kCeilingDbfs));
    if (std::fabs(rms - kTargetRmsDbfs) > 0.6) { std::printf("FAIL: rms off target\n"); ++failures; }
    if (peakDb > kCeilingDbfs + 0.05) { std::printf("FAIL: peak over the ceiling\n"); ++failures; }
    if (!WriteWav(folder + "/music.wav", samples)) ++failures;

    static uint16_t frame[kWidth * kHeight];
    View view;
    view.volume = kUnity - 80;
    view.musicRmsDb = music.RmsDbfs();
    Draw(frame, view);
    if (!WritePng(folder + "/start.png", frame)) ++failures;
    view.mark[0] = 49;
    view.mark[1] = 136;
    view.volume = 136;
    view.toast = "已标记 2：-27.5 dB，已存到卡上";
    for (const char* text : {kHint, view.toast, "寄存器 131 · 倍率 ×1/32 · 推荐", "寄存器 136 · 倍率 ×0.0562", "锯齿波 -10 dBFS 已暂停", "1 最小可听 -71.0", "2 最舒服 -27.5"})
        std::printf("width %3d: %s\n", TextWidth(std::strstr(text, "dBFS") || text == kHint ? kTiny : kSmall, text), text);
    Draw(frame, view);
    if (!WritePng(folder + "/marked.png", frame)) ++failures;
    view.toast = nullptr;
    view.playing = false;
    view.volume = kUnity;
    Draw(frame, view);
    if (!WritePng(folder + "/paused-max.png", frame)) ++failures;
    view.volume = kUnity - 36;  // -18 dB, green
    view.playing = true;
    Draw(frame, view);
    if (!WritePng(folder + "/golden.png", frame)) ++failures;
    if (NextGolden(kUnity - 37, 1) != kUnity - 36 || NextGolden(kUnity - 36, -1) != kUnity - 48 || NextGolden(kUnity, 1) != kUnity)
    {
        std::printf("FAIL: NextGolden\n");
        ++failures;
    }
    view.volume = kLowest;
    Draw(frame, view);
    if (!WritePng(folder + "/lowest.png", frame)) ++failures;
    if (MissingGlyphs() != 0) { std::printf("FAIL: %d characters the font lacks\n", MissingGlyphs()); ++failures; }
    std::printf(failures == 0 ? "ok\n" : "%d failures\n", failures);
    return failures == 0 ? 0 : 1;
}

// Audio samples from the SD card through the HAL (sample/sample.h, docs/SAMPLES.md).
//
// 1. A WAV made in memory (MakeWavHeader and a sine) is loaded as stereo float from a MemorySource: the library on
//    its own, no card needed ("sample_check: memory WAV ok").
// 2. With a card: every file in /sdcard/Apps/sample_check/Samples (made if it is not there) is probed, loaded into
//    PSRAM as mono int16, opened as a stream and read at its start and its middle; each step timed, with the RAM it
//    left. Put WAV, AIFF, FLAC, MP3 or Ogg Vorbis files there.
// 3. The first file that is not a PCM WAV is transcoded to Converted/<name>.wav (PCM16, stereo at most), with its
//    progress.
// Everything runs on a task of its own, one file after the other: the card is read there, never on an audio task,
// and its 12 KB stack is what the decoders need (docs/SAMPLES.md, "Stack": opening a FLAC file takes 8 KB below the
// call; app_main's default 3.5 KB is too little for anything but PCM, Error::StackTooSmall says so).

#include <dirent.h>
#include <sys/stat.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "cardenzaHAL.h"
#include "sample/sample.h"
#include "storage/app_dir.h"
#include "storage/storage.h"

namespace {

namespace Sample = CardenzaHAL::Sample;
namespace Storage = CardenzaHAL::Storage;

constexpr char kTag[] = "sample_check";
constexpr std::size_t kMostFiles = 64;
constexpr uint32_t kTaskStackBytes = 12 * 1024;

int Ms(int64_t since) { return static_cast<int>((esp_timer_get_time() - since + 500) / 1000); }
unsigned FreeKb(uint32_t caps) { return static_cast<unsigned>(heap_caps_get_free_size(caps) / 1024); }

const char* PoolName(Sample::Pool pool)
{
    switch (pool)
    {
    case Sample::Pool::Psram: return "PSRAM";
    case Sample::Pool::Internal: return "internal RAM";
    case Sample::Pool::Allocator: return "the firmware's allocator";
    case Sample::Pool::Buffer: return "the firmware's buffer";
    default: return "?";
    }
}

void CheckMemory()
{
    constexpr uint32_t kRate = 44100;
    constexpr uint32_t kFrames = 11025;  // 0.25 s
    std::vector<uint8_t> wav(Sample::kWavHeaderBytes + kFrames * 2);
    Sample::MakeWavHeader(wav.data(), kFrames, 1, kRate, Sample::Loop{Sample::LoopMode::Forward, 441, 10584, 0}, 69, 0);
    for (uint32_t i = 0; i < kFrames; ++i)
    {
        const auto v = static_cast<int16_t>(std::lround(16384.0 * std::sin(2.0 * 3.141592653589793 * 441.0 * i / kRate)));
        wav[Sample::kWavHeaderBytes + 2 * i] = static_cast<uint8_t>(v);
        wav[Sample::kWavHeaderBytes + 2 * i + 1] = static_cast<uint8_t>(static_cast<uint16_t>(v) >> 8);
    }
    Sample::MemorySource source(wav.data(), wav.size());
    Sample::LoadOptions options;
    options.conversion = {Sample::Type::Float32, Sample::Channels::Stereo, 0};
    Sample::Sample sample;
    const Sample::Error error = Sample::Load(source, Sample::BoardHeaps(), sample, options);
    // Frame 25 of a 441 Hz sine at 44.1 kHz is its peak: 0.5 on both sides.
    const bool right = error == Sample::Error::None && sample.Frames() == kFrames && sample.Channels() == 2 &&
                       std::fabs(sample.Float32()[50] - 0.5f) < 1e-4f && std::fabs(sample.Float32()[51] - 0.5f) < 1e-4f;
    const Sample::Info& info = sample.FileInfo();
    if (right)
        ESP_LOGI(kTag, "memory WAV ok: %u frames as stereo float in %s, loop %u-%u, root note %u", static_cast<unsigned>(sample.Frames()),
                 PoolName(sample.Where()), static_cast<unsigned>(info.loop.start), static_cast<unsigned>(info.loop.end), info.rootNote);
    else
        ESP_LOGE(kTag, "memory WAV wrong: %s", Sample::ErrorText(error));
}

bool IsPcmWav(const Sample::Info& info)
{
    return info.container == Sample::Container::Wav && info.codec == Sample::Codec::Pcm && info.format == Sample::Format::S16;
}

void CheckFile(const std::string& name, bool& transcoded)
{
    const std::string path = "Samples/" + name;
    Sample::Info info;
    int64_t start = esp_timer_get_time();
    Sample::Error error = Sample::Probe(path.c_str(), info);
    if (error != Sample::Error::None)
    {
        ESP_LOGW(kTag, "%s: %s", name.c_str(), Sample::ErrorText(error));
        if (error == Sample::Error::ReadFailed) Storage::CheckAfterIoError();
        return;
    }
    ESP_LOGI(kTag, "%s: %s, %s, %u ch, %u Hz, %u bits, %u frames (%.2f s), loop %s %u-%u, probed in %d ms", name.c_str(),
             Sample::ContainerName(info.container), Sample::CodecName(info.codec), info.channels, static_cast<unsigned>(info.sampleRate),
             info.bits, static_cast<unsigned>(info.frames), static_cast<double>(info.Seconds()),
             info.loop.mode == Sample::LoopMode::None ? "none" : "at", static_cast<unsigned>(info.loop.start),
             static_cast<unsigned>(info.loop.end), Ms(start));

    Sample::LoadOptions load;
    load.conversion = {Sample::Type::Int16, Sample::Channels::Mono, 0};
    Sample::Sample sample;
    start = esp_timer_get_time();
    error = Sample::Load(path.c_str(), sample, load);
    const int loadMs = Ms(start);
    if (error == Sample::Error::None)
        ESP_LOGI(kTag, "  load: %u KB of mono int16 in %s, %d ms (%.1fx real time); free PSRAM %u KB, internal %u KB",
                 static_cast<unsigned>(sample.Bytes() / 1024), PoolName(sample.Where()), loadMs,
                 static_cast<double>(info.Seconds()) * 1000.0 / std::max(loadMs, 1), FreeKb(MALLOC_CAP_SPIRAM),
                 FreeKb(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    else
        ESP_LOGW(kTag, "  load: %s", Sample::ErrorText(error));
    sample.Reset();

    Sample::Stream stream;
    error = Sample::Open(path.c_str(), stream);
    if (error == Sample::Error::None)
    {
        std::vector<uint8_t> block(4096);
        const auto frames = static_cast<uint32_t>(block.size() / stream.FrameBytes());
        uint32_t got = 0;
        start = esp_timer_get_time();
        error = stream.Read(info.frames / 2, block.data(), frames, got);
        const int middleMs = Ms(start);
        start = esp_timer_get_time();
        if (error == Sample::Error::None) error = stream.Read(0, block.data(), frames, got);
        ESP_LOGI(kTag, "  stream: the middle in %d ms, back to the start in %d ms: %s", middleMs, Ms(start), Sample::ErrorText(error));
        stream.Close();
    }
    else
        ESP_LOGW(kTag, "  stream: %s", Sample::ErrorText(error));

    if (!transcoded && !IsPcmWav(info) && Storage::EnsureAppDir("Converted"))
    {
        transcoded = true;
        const std::string to = "Converted/" + name.substr(0, name.rfind('.')) + ".wav";
        Sample::TranscodeOptions options;
        options.channels = Sample::Channels::Stereo;
        if (info.channels == 1) options.channels = Sample::Channels::Keep;
        options.progress = [](void*, uint32_t done, uint32_t total) {
            ESP_LOGI(kTag, "  transcode: %u / %u frames", static_cast<unsigned>(done), static_cast<unsigned>(total));
            return true;
        };
        Sample::TranscodeResult result;
        start = esp_timer_get_time();
        error = Sample::Transcode(path.c_str(), to.c_str(), options, &result);
        ESP_LOGI(kTag, "  transcode to %s: %s, %u frames, %u KB, %d ms", to.c_str(), Sample::ErrorText(error),
                 static_cast<unsigned>(result.frames), static_cast<unsigned>(result.bytes / 1024), Ms(start));
    }
}

void CheckCard()
{
    if (!Storage::IsMounted() || !Storage::EnsureAppDir("Samples"))
    {
        ESP_LOGW(kTag, "no SD card: nothing more to check");
        return;
    }
    const std::string folder = Storage::AppPath("Samples");
    // The names first, the folder closed again: the card has room for few open files.
    std::vector<std::string> names;
    if (DIR* dir = opendir(folder.c_str()))
    {
        while (dirent* entry = readdir(dir))
        {
            if (names.size() == kMostFiles) break;
            struct stat about;
            const std::string path = folder + "/" + entry->d_name;
            if (entry->d_name[0] != '.' && stat(path.c_str(), &about) == 0 && S_ISREG(about.st_mode)) names.emplace_back(entry->d_name);
        }
        closedir(dir);
    }
    std::sort(names.begin(), names.end());
    ESP_LOGI(kTag, "%u files in %s", static_cast<unsigned>(names.size()), folder.c_str());
    bool transcoded = false;
    for (const std::string& name : names) CheckFile(name, transcoded);
}

void SampleTask(void*)
{
    ESP_LOGI(kTag, "decoders: FLAC %s, MP3 %s, Vorbis %s; free PSRAM %u KB, internal %u KB; stack left %u bytes",
             Sample::HasDecoder(Sample::Codec::Flac) ? "yes" : "no", Sample::HasDecoder(Sample::Codec::Mp3) ? "yes" : "no",
             Sample::HasDecoder(Sample::Codec::Vorbis) ? "yes" : "no", FreeKb(MALLOC_CAP_SPIRAM), FreeKb(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
             static_cast<unsigned>(Sample::BoardHeaps().StackLeft()));
    CheckMemory();
    CheckCard();
    ESP_LOGI(kTag, "done; the task's stack never came closer than %u bytes to its end",
             static_cast<unsigned>(uxTaskGetStackHighWaterMark(nullptr)));
    vTaskDelete(nullptr);
}

}  // namespace

extern "C" void app_main()
{
    if (!CardenzaHAL::Init())
    {
        const auto& report = CardenzaHAL::LastInitReport();
        ESP_LOGW(kTag, "HAL init incomplete: system=%d keyboard=%d audio=%d display=%d", report.system, report.keyboard, report.audio,
                 report.display);
    }
    // Below the HAL's tasks and any audio a firmware has, on core 0.
    if (xTaskCreatePinnedToCore(SampleTask, "samples", kTaskStackBytes, nullptr, 2, nullptr, 0) != pdPASS)
        ESP_LOGE(kTag, "no room for the task's %u KB stack", static_cast<unsigned>(kTaskStackBytes / 1024));
}

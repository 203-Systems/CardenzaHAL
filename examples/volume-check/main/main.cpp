// volume-check: the codec's volume, step by step (0.5 dB, its register), with sawtooth music playing, to mark on a
// pair of headphones the quietest level still heard (1) and the most comfortable one (2). Those two points and the
// DAC's full scale (0 dB) set the board's volume table: system/settings_logic.h kVolumeRegisters, docs/SETTINGS.md
// ("The volume table"). Measured with it on 2026-12-01 (the user's headphones, this music at -10 dBFS RMS): mark 1
// at register 35 (-78 dB) is level 1, mark 2 at register 107 (-42 dB) is level 43, the default; level 127 is
// register 191 (0 dB). Run it again to check another pair of headphones or a new board against the table.
// A test firmware: it is not published.
//
// It sets the register through Audio::detail::SetVolumeRegister, the same single output level the board's volume
// setting applies: the HAL's fade around a settings write (Audio::detail::Duck) and a codec restart come back to
// the register set here, not to the board's volume. The test holds its register: if anything else sets the codec's
// level (the board's volume from the HOME menu or USB), it is logged and the test's level comes back, ramped.
//
// Keys: ADD / SUB (del, \) 0.5 dB up / down, held they repeat; with FN held, one press to the next recommended
// level (green: every 6 dB from full scale, screen.h), never repeated; 1 marks the quietest heard, 2 the most
// comfortable (again: moves the mark); space pauses the music.
//
// Never loud in a rush (the user's headphones, 2026-12-01: a held FN + ADD went from -42 dB towards 0 dB in under
// a second): above the comfortable mark (or -30 dB while there is none) the level rises only half a decibel a
// press or a repeat, repeats no faster than every 100 ms (5 dB/s), and FN jumps no higher; and the codec follows
// every change ramped, at most 1 dB a frame (5 dB in 100 ms), up or down.
// The marks: on the screen, in the log ("VOLTEST mark=1 register=49 db=-71.0") and, with a card, in
// /sdcard/Apps/VolumeCheck/marks.txt (read back at the next start).

#include <atomic>
#include <cstdio>
#include <cstring>

#include <sys/stat.h>

#include <esp_app_desc.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "audio/internal/codec_volume.h"
#include "cardenzaHAL.h"
#include "keyboard/legends.h"
#include "keyboard/led_light.h"

#include "canvas.h"
#include "music.h"
#include "screen.h"

namespace {

using namespace VolumeCheck;
namespace Audio = CardenzaHAL::Audio;
namespace Display = CardenzaHAL::Display;
namespace Keyboard = CardenzaHAL::Keyboard;
namespace Storage = CardenzaHAL::Storage;

static_assert(kWidth == Display::WIDTH && kHeight == Display::HEIGHT, "the screen is the panel's size");

constexpr char kTag[] = "volume-check";
constexpr char kFolder[] = "/sdcard/Apps/VolumeCheck";
constexpr char kFile[] = "/sdcard/Apps/VolumeCheck/marks.txt";
constexpr uint8_t kKeyAdd = 14;  // del
constexpr uint8_t kKeySub = 28;  // backslash
constexpr uint8_t kKeyOne = 2;
constexpr uint8_t kKeyTwo = 3;
constexpr int kStartRegister = kUnity - 84;  // -42 dB (x1/128, green): start quiet
constexpr int kBlockFrames = 256;
constexpr int64_t kRepeatDelayUs = 400 * 1000;
constexpr int64_t kRepeatUs = 90 * 1000, kRepeatFastUs = 45 * 1000;  // (after 10 repeats: fast; calm: screen.h)

Music g_music;
std::atomic<bool> g_playing{true};
alignas(4) uint16_t g_frame[kWidth * kHeight];

void AudioTask(void*)
{
    i2s_chan_handle_t tx = Audio::GetTxChannel();
    static int16_t mono[kBlockFrames];
    static int16_t stereo[kBlockFrames * 2];
    float fade = 1.0f;
    for (;;)
    {
        const bool playing = g_playing.load(std::memory_order_relaxed);
        if (playing || fade > 0.0f)
        {
            g_music.Render(mono, kBlockFrames);
            for (int index = 0; index < kBlockFrames; ++index)
            {
                const float target = playing ? 1.0f : 0.0f;
                fade += (target - fade) * 0.002f;  // about 10 ms
                if (!playing && fade < 0.001f) fade = 0.0f;
                const auto sample = static_cast<int16_t>(mono[index] * fade);
                stereo[index * 2] = sample;
                stereo[index * 2 + 1] = sample;
            }
        }
        else std::memset(stereo, 0, sizeof(stereo));
        std::size_t written = 0;
        i2s_channel_write(tx, stereo, sizeof(stereo), &written, portMAX_DELAY);
    }
}

bool CardReady() { return Storage::IsMounted(); }

void LoadMarks(View& view)
{
    FILE* file = std::fopen(kFile, "r");
    if (file == nullptr) return;
    char line[96];
    while (std::fgets(line, sizeof(line), file) != nullptr)
    {
        int index = 0, value = 0;
        if (std::sscanf(line, "mark%d register=%d", &index, &value) == 2 && (index == 1 || index == 2) && value >= kLowest &&
            value <= kUnity)
            view.mark[index - 1] = value;
    }
    std::fclose(file);
}

bool SaveMarks(const View& view)
{
    if (!CardReady()) return false;
    mkdir("/sdcard/Apps", 0777);
    mkdir(kFolder, 0777);
    FILE* file = std::fopen(kFile, "w");
    if (file == nullptr) return false;
    std::fprintf(file, "# volume-check: the codec's volume register (0.5 dB a step, 191 = 0xBF = 0 dB, the DAC's full scale)\n");
    std::fprintf(file, "# with sawtooth music at %.1f dBFS RMS (peaks %.1f dBFS)\n", static_cast<double>(g_music.RmsDbfs()),
                 static_cast<double>(g_music.PeakDbfs()));
    for (int index = 0; index < 2; ++index)
        if (view.mark[index] >= 0)
            std::fprintf(file, "mark%d register=%d db=%.1f %s\n", index + 1, view.mark[index],
                         static_cast<double>(RegisterDb(view.mark[index])), index == 0 ? "quietest heard" : "most comfortable");
    const bool ok = std::fclose(file) == 0;
    return ok;
}

void Apply(int value)
{
    if (!Audio::detail::SetVolumeRegister(static_cast<uint8_t>(value))) ESP_LOGW(kTag, "the codec did not take register %d", value);
}

void UpdateLeds(const View& view, bool fnHeld)
{
    using namespace Keyboard;
    LedFrame leds{};
    const uint8_t half = Light::PerceivedToLevel(6);
    const uint8_t full = Light::PerceivedToLevel(15);
    leds[kKeyAdd - 1] = view.volume < kUnity ? half : 0;
    leds[kKeySub - 1] = view.volume > kLowest ? half : 0;
    leds[kKeyOne - 1] = view.mark[0] >= 0 ? full : half;
    leds[kKeyTwo - 1] = view.mark[1] >= 0 ? full : half;
    leds[kKeyFn - 1] = fnHeld ? full : half;
    leds[kKeySpace - 1] = view.playing ? full : half;
    setLEDFrame(leds);
}

}  // namespace

extern "C" void app_main()
{
    CardenzaHAL::Init();
    const auto& report = CardenzaHAL::LastInitReport();
    const esp_app_desc_t* app = esp_app_get_description();
    ESP_LOGI(kTag, "%s %s (HAL audio=%d display=%d keyboard=%d storage=%d)", app->project_name, app->version, report.audio,
             report.display, report.keyboard, report.storage);
    if (!report.display || !report.keyboard) return;

    static View view;
    view.volume = kStartRegister;
    view.card = CardReady();
    if (view.card) LoadMarks(view);

    const int64_t normalizeStart = esp_timer_get_time();
    g_music.Normalize();
    view.musicRmsDb = g_music.RmsDbfs();
    std::printf("VOLTEST boot app=%s version=%s music_rms=%.1f music_peak=%.1f normalize_ms=%lld card=%d mark1=%d mark2=%d\n",
                app->project_name, app->version, static_cast<double>(g_music.RmsDbfs()), static_cast<double>(g_music.PeakDbfs()),
                static_cast<long long>((esp_timer_get_time() - normalizeStart) / 1000), view.card ? 1 : 0, view.mark[0], view.mark[1]);

    bool audio = Audio::Init(I2S_SLOT_MODE_STEREO);
    if (audio) audio = i2s_channel_enable(Audio::GetTxChannel()) == ESP_OK;
    // Before the music starts: the codec goes to the test's level at once (nothing sounds yet).
    int applied = view.volume;
    Apply(applied);
    if (audio) xTaskCreatePinnedToCore(AudioTask, "music", 4096, nullptr, 10, nullptr, 1);
    else ESP_LOGE(kTag, "no audio output");

    Keyboard::enableLED(true);
    bool held[Keyboard::KEY_COUNT + 1] = {};
    int64_t repeatAt = 0;
    int repeats = 0;
    int64_t toastUntil = 0;
    char toast[64] = {};
    int64_t changedAt = -1;
    TickType_t wake = xTaskGetTickCount();
    for (;;)
    {
        const int64_t now = esp_timer_get_time();
        Keyboard::updateKeyList();
        bool down[Keyboard::KEY_COUNT + 1] = {};
        for (const auto& point : Keyboard::keyList())
        {
            const uint8_t key = Keyboard::getKeyNum(point);
            if (key >= 1 && key <= Keyboard::KEY_COUNT) down[key] = true;
        }
        const bool fn = down[Keyboard::kKeyFn];
        // A step (screen.h NextVolume): 0.5 dB, or with FN (a press, never repeated) to the next green one, never
        // past the ceiling upwards.
        auto adjust = [&](int direction, bool jump) {
            bool refused = false;
            const int next = NextVolume(view, direction, jump, refused);
            if (refused)
            {
                std::snprintf(toast, sizeof(toast), "高于舒适音量：每次只升 0.5 dB");
                toastUntil = now + 2000 * 1000;
            }
            if (next == view.volume) return;
            view.volume = next;
            changedAt = now;
        };
        for (uint8_t key = 1; key <= Keyboard::KEY_COUNT; ++key)
        {
            const bool pressed = down[key] && !held[key];
            if ((key == kKeyAdd || key == kKeySub) && down[key])
            {
                const int direction = key == kKeyAdd ? 1 : -1;
                if (pressed)
                {
                    adjust(direction, fn);
                    repeatAt = now + kRepeatDelayUs;
                    repeats = 0;
                }
                else if (!fn && now >= repeatAt)  // FN jumps never repeat
                {
                    adjust(direction, false);
                    repeatAt = now + (CalmRise(view, direction) ? kCalmRepeatMs * 1000LL : repeats < 10 ? kRepeatUs : kRepeatFastUs);
                    ++repeats;
                }
            }
            else if (pressed && (key == kKeyOne || key == kKeyTwo))
            {
                const int index = key == kKeyOne ? 0 : 1;
                view.mark[index] = view.volume;
                const bool saved = SaveMarks(view);
                std::printf("VOLTEST mark=%d register=%d db=%.1f golden=%d saved=%d\n", index + 1, view.volume,
                            static_cast<double>(RegisterDb(view.volume)), Golden(view.volume) ? 1 : 0, saved ? 1 : 0);
                char db[16];
                std::snprintf(db, sizeof(db), "%.1f", static_cast<double>(RegisterDb(view.volume)));
                std::snprintf(toast, sizeof(toast), "已标记 %d：%s dB%s", index + 1, db, saved ? "，已存到卡上" : view.card ? "，存卡失败" : "");
                toastUntil = now + 2000 * 1000;
            }
            else if (pressed && key == Keyboard::kKeySpace)
            {
                view.playing = !view.playing;
                g_playing.store(view.playing);
            }
            held[key] = down[key];
        }
        // The codec: held at the test's level (anything else that set it is logged, and the level ramps back from
        // there), and every change ramped, at most kRampPerFrame registers (1 dB) a frame.
        if (const int codec = Audio::detail::VolumeRegister(); codec != applied)
        {
            std::printf("VOLTEST codec set elsewhere register=%d db=%.1f, back to register=%d\n", codec,
                        static_cast<double>(RegisterDb(codec)), view.volume);
            applied = codec;
        }
        if (applied != view.volume)
        {
            applied = RampToward(applied, view.volume);
            Apply(applied);
        }
        if (changedAt >= 0 && now - changedAt > 1000 * 1000)
        {
            std::printf("VOLTEST volume register=%d db=%.1f\n", view.volume, static_cast<double>(RegisterDb(view.volume)));
            changedAt = -1;
        }
        view.toast = now < toastUntil ? toast : nullptr;
        UpdateLeds(view, fn);
        Draw(g_frame, view);
        Display::PresentChanged(g_frame);
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(20));
    }
}

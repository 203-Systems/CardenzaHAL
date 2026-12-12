#include "audio.h"
#include "codec/es8156.h"
#include "internal/codec_volume.h"
#include "internal/duck.h"
#include "../board/pins.h"
#include "../system/system.h"
#include "system/settings_appliers.h"
#include "system/settings_logic.h"

#include <esp_attr.h>
#include <esp_log.h>
#include <driver/gpio.h>
#include <driver/i2s_std.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <atomic>
#include <mutex>

namespace CardenzaHAL::Audio {

namespace {

i2s_chan_handle_t txChannel = nullptr;
i2s_slot_mode_t outputMode = I2S_SLOT_MODE_STEREO;
std::atomic<bool> codecReady{false};
std::mutex codecMutex;
int64_t nextCodecAttemptUs = 0;
bool codecStandbyRequested = false;
bool ownedTxStopPending = false;
constexpr int64_t kCodecRetryUs = 1000 * 1000;
// The output's level, one value whichever way it was set (SetVolume's percent, the board's volume setting through
// detail::SetVolumeRegister, a test's register): the codec's volume register. Every path that writes the codec's
// volume writes this one: a codec that starts or restarts (Init, a retry, after StandbyCodec), and Duck coming
// back up after a flash write. outputVolume is the percent GetVolume gives (SetVolume's, or the nearest).
std::atomic<uint8_t> outputRegister{0xBF};
std::atomic<uint8_t> outputVolume{100};
bool ducked = false;  // Duck(true) holds the codec down: a level set meanwhile is kept for Duck(false) (codecMutex)

constexpr char kLogTag[] = "CardenzaAudio";
constexpr uint8_t kUnityRegister = 0xBF;  // the codec's 0 dB, the DAC's full scale

// Written by the TX DMA interrupt only (one writer, aligned 32-bit words: no atomic read-modify-write,
// which would be a library call with PSRAM on), read by anyone.
volatile uint32_t txSent = 0;
volatile uint32_t txEmpty = 0;

bool IRAM_ATTR OnTxSent(i2s_chan_handle_t, i2s_event_data_t*, void*)
{
    txSent = txSent + 1;
    return false;
}

// The queue of written buffers was empty when the DMA wanted the next: it sends silence.
bool IRAM_ATTR OnTxEmpty(i2s_chan_handle_t, i2s_event_data_t*, void*)
{
    txEmpty = txEmpty + 1;
    return false;
}

constexpr i2s_port_t kAudioPort = I2S_NUM_1;
constexpr uint32_t kSampleRate = 44100;
// Match the NullPerator baseline: 6 x 256 frames provide ~34.8 ms at 44.1 kHz.
constexpr size_t kDmaFrameCount = 256;
constexpr size_t kDmaDescriptorCount = 6;

i2s_std_slot_config_t MakeSlotConfig(i2s_slot_mode_t mode)
{
    i2s_std_slot_config_t slots = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, mode);
    slots.slot_bit_width = I2S_SLOT_BIT_WIDTH_32BIT;
    slots.ws_width = 32;
    // ESP32-S3 MONO + BOTH copies one PCM sample to both wire slots.
    // STEREO + BOTH consumes interleaved left/right PCM samples.
    slots.slot_mask = I2S_STD_SLOT_BOTH;
    return slots;
}

esp_err_t EnsureI2sInitialized(i2s_slot_mode_t mode)
{
    if (mode != I2S_SLOT_MODE_MONO && mode != I2S_SLOT_MODE_STEREO)
    {
        return ESP_ERR_INVALID_ARG;
    }

    if (txChannel != nullptr)
    {
        if (mode == outputMode)
        {
            return ESP_OK;
        }
        // ESP-IDF rejects reconfiguration while the channel is enabled.
        const i2s_std_slot_config_t slots = MakeSlotConfig(mode);
        const esp_err_t status = i2s_channel_reconfig_std_slot(txChannel, &slots);
        if (status == ESP_OK)
        {
            outputMode = mode;
        }
        return status;
    }

    i2s_chan_config_t channelConfig = I2S_CHANNEL_DEFAULT_CONFIG(kAudioPort, I2S_ROLE_MASTER);
    channelConfig.dma_desc_num = kDmaDescriptorCount;
    channelConfig.dma_frame_num = kDmaFrameCount;
    channelConfig.auto_clear = true;

    esp_err_t status = i2s_new_channel(&channelConfig, &txChannel, nullptr);
    if (status != ESP_OK)
    {
        txChannel = nullptr;
        return status;
    }

    i2s_std_config_t standardConfig = {
        .clk_cfg = {
            .sample_rate_hz = kSampleRate,
            .clk_src = I2S_CLK_SRC_DEFAULT,
            .ext_clk_freq_hz = 0,
            .mclk_multiple = I2S_MCLK_MULTIPLE_256,
        },
        .slot_cfg = MakeSlotConfig(mode),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED,
            .bclk = static_cast<gpio_num_t>(Pins::kSpeakerBck),
            .ws = static_cast<gpio_num_t>(Pins::kSpeakerWs),
            .dout = static_cast<gpio_num_t>(Pins::kSpeakerDataOut),
            .din = I2S_GPIO_UNUSED,
            .invert_flags = {
                .mclk_inv = false,
                .bclk_inv = false,
                .ws_inv = false,
            },
        },
    };

    status = i2s_channel_init_std_mode(txChannel, &standardConfig);
    if (status != ESP_OK)
    {
        i2s_del_channel(txChannel);
        txChannel = nullptr;
    }
    else
    {
        outputMode = mode;
        // GetTxCounters. Optional: without them the counters stay at zero.
        i2s_event_callbacks_t callbacks = {};
        callbacks.on_sent = OnTxSent;
        callbacks.on_send_q_ovf = OnTxEmpty;
        if (i2s_channel_register_event_callback(txChannel, &callbacks, nullptr) != ESP_OK)
            ESP_LOGW(kLogTag, "TX counters unavailable");
    }

    return status;
}

bool EnsureCodecReady()
{
    if (codecReady.load(std::memory_order_relaxed)) return true;
    const int64_t now = esp_timer_get_time();
    if (now < nextCodecAttemptUs) return false;
    nextCodecAttemptUs = now + kCodecRetryUs;

    if (CardenzaHAL::System::GetI2CBus() == nullptr)
    {
        if (!CardenzaHAL::System::Init())
        {
            ESP_LOGE(kLogTag, "Failed to initialize I2C bus for audio codec");
            return false;
        }
    }

    // The codec starts at the output's level (or silent while a flash write holds it down).
    if (!Codec::ES8156::SetVolumeRegister(ducked ? 0 : outputRegister.load(std::memory_order_relaxed)) ||
        !Codec::ES8156::Init())
    {
        ESP_LOGW(kLogTag, "ES8156 codec unavailable; a later preparation can retry");
        return false;
    }
    codecReady.store(true, std::memory_order_release);
    return true;
}

// The board's settings (system/settings_appliers.h): the volume, a level whose codec register the settings'
// table gives (system/settings_logic.h kVolumeRegisters), not a percent; and the fade around a flash write.
void ApplyBoardVolume(int level)
{
    (void)detail::SetVolumeRegister(Settings::detail::VolumeRegister(level));
}

void DuckForFlash(bool writing)
{
    detail::Duck(writing);
}

}  // namespace

bool Init(i2s_slot_mode_t mode)
{
    // Before the codec starts (and outside codecMutex, which the applier takes): once CardenzaHAL::Init read the
    // board's volume, the codec starts at it.
    Settings::OnChange(Settings::Id::Volume, ApplyBoardVolume);
    (void)Settings::OnFlashWrite(DuckForFlash, Settings::kFlashGuardAudio);
    std::lock_guard<std::mutex> lock(codecMutex);
    if (codecStandbyRequested || EnsureI2sInitialized(mode) != ESP_OK) return false;
    if (ownedTxStopPending)
    {
        const esp_err_t stopped = i2s_channel_disable(txChannel);
        if (stopped != ESP_OK && stopped != ESP_ERR_INVALID_STATE) return false;
        ownedTxStopPending = false;
    }
    if (codecReady.load(std::memory_order_relaxed)) return true;
    // Initialization owns codec startup, including its clock prerequisite.
    // Fresh DMA is zeroed; preserve a caller's already-running native TX.
    const esp_err_t started = i2s_channel_enable(txChannel);
    if (started != ESP_OK && started != ESP_ERR_INVALID_STATE) return false;
    const bool ready = EnsureCodecReady();
    if (started == ESP_OK)
    {
        ownedTxStopPending = true;
        if (i2s_channel_disable(txChannel) != ESP_OK)
        {
            codecReady.store(false, std::memory_order_release);
            return false;
        }
        ownedTxStopPending = false;
    }
    return ready;
}

i2s_chan_handle_t GetTxChannel()
{
    return txChannel;
}

TxCounters GetTxCounters()
{
    TxCounters counters;
    counters.sent = txSent;
    counters.empty = txEmpty;
    return counters;
}

bool IsCodecReady()
{
    return codecReady.load(std::memory_order_acquire);
}

bool StandbyCodec()
{
    std::lock_guard<std::mutex> lock(codecMutex);
    codecStandbyRequested = true;
    codecReady.store(false, std::memory_order_release);
    nextCodecAttemptUs = 0;
    return Codec::ES8156::SetEnabled(false);
}

bool RestoreOutputPins()
{
    std::lock_guard<std::mutex> lock(codecMutex);
    if (txChannel == nullptr) return false;
    i2s_std_gpio_config_t gpio = {};
    gpio.mclk = I2S_GPIO_UNUSED;
    gpio.bclk = static_cast<gpio_num_t>(Pins::kSpeakerBck);
    gpio.ws = static_cast<gpio_num_t>(Pins::kSpeakerWs);
    gpio.dout = static_cast<gpio_num_t>(Pins::kSpeakerDataOut);
    gpio.din = I2S_GPIO_UNUSED;
    if (i2s_channel_reconfig_std_gpio(txChannel, &gpio) != ESP_OK) return false;
    codecStandbyRequested = false;
    return true;
}

namespace {

// Sets the output's level (codecMutex held): kept, and written to the codec when it runs and no flash write holds
// it down.
bool ApplyRegisterLocked(uint8_t reg, uint8_t percent)
{
    outputRegister.store(reg, std::memory_order_relaxed);
    outputVolume.store(percent, std::memory_order_relaxed);
    if (!codecReady.load(std::memory_order_relaxed)) return false;
    if (ducked) return true;  // Duck(false) brings it up to this one
    const bool applied = Codec::ES8156::SetVolumeRegister(reg);
    if (!applied)
    {
        codecReady.store(false, std::memory_order_release);
        nextCodecAttemptUs = esp_timer_get_time() + kCodecRetryUs;
    }
    return applied;
}

}  // namespace

bool SetVolume(uint8_t value)
{
    if (value > 100)
    {
        value = 100;
    }

    std::lock_guard<std::mutex> lock(codecMutex);
    return ApplyRegisterLocked(Codec::ES8156::RegisterForPercent(value), value);
}

uint8_t GetVolume()
{
    return outputVolume.load(std::memory_order_relaxed);
}

namespace detail {

bool SetVolumeRegister(uint8_t value)
{
    if (value > kUnityRegister) value = kUnityRegister;  // above 0 dB the codec's digital gain clips: never
    const auto percent = static_cast<uint8_t>((value * 100U + kUnityRegister / 2) / kUnityRegister);
    std::lock_guard<std::mutex> lock(codecMutex);
    return ApplyRegisterLocked(value, percent);
}

uint8_t VolumeRegister()
{
    return outputRegister.load(std::memory_order_relaxed);
}

void Duck(bool down)
{
    // The codec's register is linear in dB: 12 steps between silence and the output's level (outputRegister,
    // whichever way it was set), 2 ms apart, about 25 ms end to end. While down, a level set meanwhile is kept
    // (ApplyRegisterLocked) and a codec that restarts starts silent; coming back up ends exactly on the level set
    // by then.
    constexpr int kSteps = 12;
    std::lock_guard<std::mutex> lock(codecMutex);
    if (ducked == down) return;
    ducked = down;
    if (!codecReady.load(std::memory_order_relaxed)) return;
    const int level = outputRegister.load(std::memory_order_relaxed);
    if (level == 0) return;
    for (int step = 1; step <= kSteps; ++step)
    {
        const int at = down ? level * (kSteps - step) / kSteps : level * step / kSteps;
        if (!Codec::ES8156::SetVolumeRegister(static_cast<uint8_t>(at))) return;
        if (step < kSteps) vTaskDelay(pdMS_TO_TICKS(2));
    }
    if (down) vTaskDelay(pdMS_TO_TICKS(2));  // the last buffer at zero has left the DAC's ramp
}

}  // namespace detail

}  // namespace CardenzaHAL::Audio

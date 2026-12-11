// storage/io_queue.h on the board: one FreeRTOS task, made when there is work and gone after 10 s without any.

#include "storage/io_queue.h"

#include <cstddef>
#include <mutex>

#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <sdkconfig.h>

#ifndef CONFIG_CARDENZA_HAL_STORAGE_IO_STACK
#define CONFIG_CARDENZA_HAL_STORAGE_IO_STACK 5120
#endif
#ifndef CONFIG_CARDENZA_HAL_STORAGE_IO_PRIORITY
#define CONFIG_CARDENZA_HAL_STORAGE_IO_PRIORITY 2
#endif

namespace CardenzaHAL::Storage::Io {

namespace {

constexpr char kTag[] = "CardenzaStorage";
constexpr std::size_t kMaxJobs = 8;
constexpr std::size_t kQueueLength = 16;
constexpr int64_t kIdleUs = 10 * 1000 * 1000;  // the task ends after this long with nothing to do

struct Posted {
    void (*fn)(void*) = nullptr;
    void* context = nullptr;
};

std::mutex g_mutex;  // everything below
TaskHandle_t g_task = nullptr;
void (*g_jobs[kMaxJobs])() = {};
bool g_runJobs = false;
int64_t g_wakeAtUs = 0;  // 0: no wake asked for
Posted g_queue[kQueueLength];
std::size_t g_head = 0;
std::size_t g_count = 0;

int64_t NowUs()
{
    return esp_timer_get_time();
}

void Task(void*)
{
    int64_t idleSinceUs = NowUs();
    for (;;)
    {
        Posted posted;
        bool runJobs = false;
        TickType_t wait = 0;
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            const int64_t now = NowUs();
            if (g_count > 0)
            {
                posted = g_queue[g_head];
                g_head = (g_head + 1) % kQueueLength;
                --g_count;
            }
            else if (g_runJobs || (g_wakeAtUs != 0 && now >= g_wakeAtUs))
            {
                runJobs = true;
                g_runJobs = false;
                if (g_wakeAtUs != 0 && now >= g_wakeAtUs) g_wakeAtUs = 0;
            }
            else if (g_wakeAtUs == 0 && now - idleSinceUs >= kIdleUs)
            {
                // Nothing to do for a while: the task goes, and its stack with it. Run and Post make it again (they
                // take g_mutex, so nothing posted meanwhile is missed).
                g_task = nullptr;
                vTaskDelete(nullptr);
                return;
            }
            else
            {
                const int64_t until = g_wakeAtUs != 0 ? g_wakeAtUs : idleSinceUs + kIdleUs;
                const int64_t ms = (until - now + 999) / 1000;
                wait = pdMS_TO_TICKS(ms > 0 ? ms : 1);
                if (wait == 0) wait = 1;
            }
        }
        if (posted.fn != nullptr)
        {
            posted.fn(posted.context);
            idleSinceUs = NowUs();
            continue;
        }
        if (runJobs)
        {
            void (*jobs[kMaxJobs])() = {};
            {
                std::lock_guard<std::mutex> lock(g_mutex);
                for (std::size_t i = 0; i < kMaxJobs; ++i) jobs[i] = g_jobs[i];
            }
            for (auto* job : jobs)
                if (job != nullptr) job();
            idleSinceUs = NowUs();
            continue;
        }
        ulTaskNotifyTake(pdTRUE, wait);
    }
}

// With g_mutex held.
bool EnsureTaskLocked()
{
    if (g_task != nullptr) return true;
    if (xTaskCreate(Task, "storage_io", CONFIG_CARDENZA_HAL_STORAGE_IO_STACK, nullptr, CONFIG_CARDENZA_HAL_STORAGE_IO_PRIORITY,
                    &g_task) != pdPASS)
    {
        g_task = nullptr;
        ESP_LOGW(kTag, "no RAM for the card's task (%d bytes of stack)", CONFIG_CARDENZA_HAL_STORAGE_IO_STACK);
        return false;
    }
    return true;
}

}  // namespace

bool Run(void (*job)())
{
    if (job == nullptr) return false;
    std::lock_guard<std::mutex> lock(g_mutex);
    bool registered = false;
    for (auto& slot : g_jobs)
        if (slot == job) registered = true;
    for (auto& slot : g_jobs)
        if (!registered && slot == nullptr)
        {
            slot = job;
            registered = true;
        }
    if (!registered || !EnsureTaskLocked()) return false;
    g_runJobs = true;
    xTaskNotifyGive(g_task);
    return true;
}

bool Post(void (*fn)(void*), void* context)
{
    if (fn == nullptr) return false;
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_count >= kQueueLength || !EnsureTaskLocked()) return false;
    g_queue[(g_head + g_count) % kQueueLength] = Posted{fn, context};
    ++g_count;
    xTaskNotifyGive(g_task);
    return true;
}

bool OnIoTask()
{
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_task != nullptr && xTaskGetCurrentTaskHandle() == g_task;
}

void WakeIn(uint32_t delayMs)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    const int64_t at = NowUs() + static_cast<int64_t>(delayMs) * 1000;
    if (g_wakeAtUs == 0 || at < g_wakeAtUs) g_wakeAtUs = at;
    // The jobs registered are why it wakes; the task (made if it went) sets its timeout from the new time.
    if (EnsureTaskLocked() && xTaskGetCurrentTaskHandle() != g_task) xTaskNotifyGive(g_task);
}

}  // namespace CardenzaHAL::Storage::Io

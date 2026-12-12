// storage/io_queue.h on a computer (tests, simulators; not part of the ESP-IDF component): no task, the work runs at
// once on the calling thread. A job that runs Run itself (directly or through what it calls) is run again after it
// returns, not inside itself. A wake-up asked for with WakeIn waits for HostCard::RunIoJobs (storage/card_host.h).

#include "storage/io_queue.h"

#include <cstddef>

#include "storage/card_host.h"

namespace CardenzaHAL::Storage {

namespace {
constexpr std::size_t kMaxJobs = 8;
void (*g_jobs[kMaxJobs])() = {};
thread_local int g_depth = 0;
thread_local bool g_again = false;
int64_t g_wakeInMs = -1;
}  // namespace

namespace Io {

bool Run(void (*job)())
{
    if (job == nullptr) return false;
    bool registered = false;
    for (auto& slot : g_jobs)
        if (slot == job) registered = true;
    for (auto& slot : g_jobs)
        if (!registered && slot == nullptr)
        {
            slot = job;
            registered = true;
        }
    if (!registered) return false;
    if (g_depth > 0)
    {
        g_again = true;
        return true;
    }
    ++g_depth;
    do
    {
        g_again = false;
        job();
    } while (g_again);
    --g_depth;
    return true;
}

bool Post(void (*fn)(void*), void* context)
{
    if (fn == nullptr) return false;
    ++g_depth;
    fn(context);
    --g_depth;
    return true;
}

bool OnIoTask()
{
    return g_depth > 0;
}

void WakeIn(uint32_t delayMs)
{
    if (g_wakeInMs < 0 || delayMs < g_wakeInMs) g_wakeInMs = delayMs;
}

}  // namespace Io

namespace HostCard {

int64_t IoWakeInMs()
{
    return g_wakeInMs;
}

void RunIoJobs()
{
    g_wakeInMs = -1;
    void (*jobs[kMaxJobs])() = {};
    for (std::size_t i = 0; i < kMaxJobs; ++i) jobs[i] = g_jobs[i];
    ++g_depth;
    for (auto* job : jobs)
        if (job != nullptr) job();
    --g_depth;
}

}  // namespace HostCard

}  // namespace CardenzaHAL::Storage

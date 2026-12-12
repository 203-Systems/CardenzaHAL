// Storage::FreeBytes (storage/storage.h): FAT's free-cluster count, taken on the card's task (storage/io_queue.h) and
// kept until the card changes (internal/space.h), adjusted meanwhile by what the file library writes and removes.

#include <esp_timer.h>
#include <esp_vfs_fat.h>

#include <mutex>

#include "storage/internal/space.h"
#include "storage/io_queue.h"
#include "storage/storage.h"

namespace CardenzaHAL::Storage {

namespace {

constexpr int64_t kRecountAfterUs = 60LL * 1000 * 1000;  // a count older than this is taken again when asked for

std::mutex g_mutex;  // everything below; taken before the card's state lock (storage.cpp), never after it
uint64_t g_free = 0;
bool g_known = false;
bool g_asked = false;       // a count is posted and has not started
uint32_t g_generation = 0;  // the card the count is of (detail::MountGeneration)
int64_t g_countedAtUs = 0;

// With g_mutex held.
bool KnownLocked()
{
    return g_known && g_generation == detail::MountGeneration();
}

bool Count(void* free)
{
    uint64_t total = 0;
    return esp_vfs_fat_info(kMountPoint, &total, static_cast<uint64_t*>(free)) == ESP_OK;
}

// On the card's task: f_getfree, which reads the whole allocation table the first time on some cards.
void CountJob(void*)
{
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_asked = false;
    }
    if (!IsMounted() || LentToComputer()) return;
    const uint32_t generation = detail::MountGeneration();
    uint64_t free = 0;
    if (!detail::WithFileSystem(Count, &free) || generation != detail::MountGeneration()) return;
    std::lock_guard<std::mutex> lock(g_mutex);
    g_free = free;
    g_known = true;
    g_generation = generation;
    g_countedAtUs = esp_timer_get_time();
}

// Asks the card's task for a count, once while one waits (without g_mutex: a computer's task runs it inline).
void AskForCount()
{
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_asked) return;
        g_asked = true;
    }
    if (!IsMounted() || LentToComputer() || !Io::Post(CountJob, nullptr))
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_asked = false;
    }
}

}  // namespace

uint64_t FreeBytes()
{
    bool stale = false;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        stale = !KnownLocked() || esp_timer_get_time() - g_countedAtUs > kRecountAfterUs;
    }
    if (stale) AskForCount();
    std::lock_guard<std::mutex> lock(g_mutex);
    return KnownLocked() ? g_free : 0;
}

bool FreeBytesKnown()
{
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (KnownLocked()) return true;
    }
    AskForCount();
    std::lock_guard<std::mutex> lock(g_mutex);
    return KnownLocked();
}

void RefreshFreeBytes()
{
    AskForCount();
}

namespace detail {

void AdjustFreeBytes(int64_t bytes)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!KnownLocked()) return;
    if (bytes > 0) g_free = static_cast<uint64_t>(bytes) >= g_free ? 0 : g_free - static_cast<uint64_t>(bytes);
    else
    {
        const uint64_t capacity = GetCapacity();
        g_free += static_cast<uint64_t>(-bytes);
        if (capacity != 0 && g_free > capacity) g_free = capacity;
    }
}

}  // namespace detail

}  // namespace CardenzaHAL::Storage

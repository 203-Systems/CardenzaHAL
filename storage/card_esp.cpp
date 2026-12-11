// storage/internal/card.h on the board: the C library's calls, the card of storage/storage.h and this firmware's
// folder of storage/app_dir.h.

#include "storage/internal/card.h"

#include <algorithm>
#include <cstdio>
#include <fcntl.h>
#include <unistd.h>

#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_timer.h>

#include "storage/app_dir.h"
#include "storage/internal/space.h"
#include "storage/storage.h"

namespace CardenzaHAL::Storage::detail {

const FileOps& Ops()
{
    static const FileOps ops{
        [](const char* path, int flags, int mode) { return ::open(path, flags, mode); },
        [](int fd, void* data, std::size_t bytes) { return ::read(fd, data, bytes); },
        [](int fd, const void* data, std::size_t bytes) { return ::write(fd, data, bytes); },
        [](int fd, const void* data, std::size_t bytes, off_t offset) { return ::pwrite(fd, data, bytes, offset); },
        [](int fd) { return ::fsync(fd); },
        [](int fd) { return ::close(fd); },
        [](const char* from, const char* to) { return std::rename(from, to); },
        [](const char* path) { return ::unlink(path); },
        [](const char* path) { return ::mkdir(path, 0775); },
        [](const char* path) { return ::rmdir(path); },
        [](const char* path, struct stat* info) { return ::stat(path, info); },
        [](int fd, struct stat* info) { return ::fstat(fd, info); },
    };
    return ops;
}

std::string CardRoot()
{
    return kMountPoint;
}

Error CardAccess()
{
    if (LentToComputer()) return Error::Lent;
    return IsMounted() ? Error::None : Error::NoCard;
}

bool CardAnswers()
{
    return CheckAfterIoError();
}

void SpaceChanged(int64_t bytes)
{
    AdjustFreeBytes(bytes);
}

Error Room(uint64_t bytes, bool margin)
{
    if (!FreeBytesKnown()) return Error::None;
    const uint64_t free = FreeBytes();
    const uint64_t need = bytes + (margin ? std::max<uint64_t>(1024 * 1024, GetCapacity() / 100) : 0);
    if (free >= need) return Error::None;
    RefreshFreeBytes();  // a count that is out of date says so at the next attempt
    return Error::Full;
}

uint32_t NowMs()
{
    return static_cast<uint32_t>(esp_timer_get_time() / 1000);
}

void* AllocateIoBlock(std::size_t bytes)
{
    // The card's DMA reaches internal RAM only (from PSRAM the driver copies a sector at a time).
    return heap_caps_malloc(bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT);
}

void FreeIoBlock(void* block)
{
    heap_caps_free(block);
}

std::string AppFolder()
{
    return AppDir();
}

void Warn(const char* line)
{
    ESP_LOGW("CardenzaStorage", "%s", line);
}

}  // namespace CardenzaHAL::Storage::detail

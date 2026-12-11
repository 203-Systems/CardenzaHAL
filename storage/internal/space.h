#pragma once

// The free space on the card (storage/storage.h FreeBytes, storage/free_space.cpp) and what it needs of
// storage/storage.cpp. Internal to the HAL.

#include <cstdint>

namespace CardenzaHAL::Storage::detail {

    // Changes at every mount, unmount, lent card and lost card: a free-space count from before it is stale.
    uint32_t MountGeneration();
    // Calls `use(context)` while the card's file system stays registered (an unmount waits for it); false without
    // calling it when the file system is not registered.
    bool WithFileSystem(bool (*use)(void* context), void* context);
    // The file library wrote (positive) or freed (negative) about this many bytes: the known free space follows.
    void AdjustFreeBytes(int64_t bytes);

}  // namespace CardenzaHAL::Storage::detail

#pragma once

#include <cstdint>

namespace CardenzaHAL::Storage {

    // Where Init mounts the card's FAT file system.
    inline constexpr char kMountPoint[] = "/sdcard";

    // Mounts the card at kMountPoint. False without a card, and while it is lent to a computer (below).
    bool Init();
    bool IsMounted();
    // The card is lent to a computer as a USB drive (usb/drive.h, USB::Drive::Share): the file system is
    // unmounted until the computer gives it back (Init and every file operation fail meanwhile).
    bool LentToComputer();
    // Call after filesystem I/O fails, with the file closed. A healthy card
    // stays mounted (e.g. disk full); a lost card is retired on the next Init.
    // (The file library, storage/files.h, calls it itself.)
    bool CheckAfterIoError();
    // The card's size in bytes (0 without a card), not what is free on it: FreeBytes.
    uint64_t GetCapacity();

    // The free space on the card in bytes, as last counted and adjusted since by what the file library
    // (storage/files.h) wrote and removed; 0 while it is not known (FreeBytesKnown). It never counts on the caller's
    // task: a count is FAT's (f_getfree), which on some cards reads the whole allocation table the first time
    // (seconds on a large card). It runs on the card's task (storage/io_queue.h), asked for by the first call, by
    // a call when the last count is over a minute old, and by RefreshFreeBytes. A mount, a lent card or a lost one
    // makes it unknown until counted again. (storage/free_space.cpp)
    uint64_t FreeBytes();
    bool FreeBytesKnown();
    // Counts again on the card's task (after the firmware wrote much outside the file library, say).
    void RefreshFreeBytes();
}

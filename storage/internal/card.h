#pragma once

// What the file library (storage/files.h, settings_file.h, save_slots.h: plain POSIX) asks of the card it runs on.
// The board's answers are storage/card_esp.cpp (the component); a computer's, for tests and simulators,
// storage/card_host.cpp (storage/card_host.h). The build links one of them. Internal to the HAL.

#include <cstddef>
#include <cstdint>
#include <string>
#include <sys/stat.h>
#include <sys/types.h>

#include "storage/files.h"

namespace CardenzaHAL::Storage::detail {

    // The calls that change or read a file, one table so a computer's tests can make the card lose power between any
    // two of them (storage/card_host.h). On the board they are the C library's.
    struct FileOps {
        int (*open)(const char* path, int flags, int mode);
        ssize_t (*read)(int fd, void* data, std::size_t bytes);
        ssize_t (*write)(int fd, const void* data, std::size_t bytes);
        ssize_t (*pwrite)(int fd, const void* data, std::size_t bytes, off_t offset);
        int (*fsync)(int fd);
        int (*close)(int fd);
        int (*rename)(const char* from, const char* to);
        int (*unlink)(const char* path);
        int (*mkdir)(const char* path);
        int (*rmdir)(const char* path);
        int (*stat)(const char* path, struct stat* info);
        int (*fstat)(int fd, struct stat* info);
    };
    const FileOps& Ops();

    // The card's root: Storage::kMountPoint on the board. Empty: nothing is on a card (a computer's plain files).
    std::string CardRoot();
    // Whether the card can be used now: None, NoCard (none mounted) or Lent (a computer has it).
    Error CardAccess();
    // After an operation on the card failed (its file closed): true when the card still answers
    // (Storage::CheckAfterIoError); false retires it.
    bool CardAnswers();
    // The library changed what the card holds by about `bytes` (negative: freed): the free space follows.
    void SpaceChanged(int64_t bytes);
    // None when the card has room for `bytes` (plus the margin of WriteOptions::reserveBytes when `margin`), or when
    // its free space is not known yet; Full when it is known not to.
    Error Room(uint64_t bytes, bool margin);
    // Milliseconds from any fixed point (the board's start).
    uint32_t NowMs();
    // A block the card's DMA can read from and write into (internal RAM on the board); null when there is none.
    void* AllocateIoBlock(std::size_t bytes);
    void FreeIoBlock(void* block);
    // This firmware's folder (Storage::AppDir()).
    std::string AppFolder();
    // A line for the log (tag CardenzaStorage, a warning).
    void Warn(const char* line);

}  // namespace CardenzaHAL::Storage::detail

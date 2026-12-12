#pragma once

// The card for a computer's build of the file library (storage/files.h, settings_file.h, save_slots.h): a folder of
// the computer stands for the card, for tests and simulators. Link storage/card_host.cpp and
// storage/io_queue_host.cpp with the library's sources instead of the board's (card_esp.cpp, io_queue.cpp,
// storage.cpp). Not part of the ESP-IDF component.
//
// Paths below Root() are on the card: they follow its state (no card, lent, power cut); other paths are plain files.
// One thread at a time (tests); the settings set here are global.

#include <cstdint>
#include <string>
#include <vector>

namespace CardenzaHAL::Storage::HostCard {

    // Back to a card that is there, with no root, no free-space count, no power cut and the real clock.
    void Reset();
    // The folder that stands for the card's mount point (it must exist). Empty: no path is on a card.
    void SetRoot(const std::string& root);
    const std::string& Root();
    // This firmware's folder (Storage::AppDir()): relative paths resolve there. Default: <root>/Apps/HostApp.
    void SetAppFolder(const std::string& folder);
    // No card mounted (NoCard), lent to a computer (Lent).
    void SetPresent(bool present);
    void SetLent(bool lent);
    // What the card says when asked after a failed operation (CheckAfterIoError): false retires it (not present).
    void SetAnswers(bool answers);
    // How many times it was asked.
    int AnswersAsked();

    // The free space the library sees (Storage::FreeBytes): -1, not known (the default), else bytes, adjusted by
    // what the library writes and removes.
    void SetFreeBytes(int64_t bytes);
    int64_t FreeBytes();
    // Writes on the card beyond this many bytes from now fail as a full card does (ENOSPC; a write that crosses it is
    // cut short). -1: no limit (the default).
    void SetWriteLimit(int64_t bytes);

    // The power goes after `operations` more changes on the card (open for writing, write, pwrite, fsync, close of a
    // file opened for writing, rename, unlink, mkdir, rmdir): that one and every call on the card after it fail with EIO, as a card with no
    // power, until RestorePower (a new start). -1: never. Descriptors are still closed for real.
    void CutPowerAfter(int operations);
    void RestorePower();
    bool PowerCut();
    // Changes made on the card since Reset (to know how many steps an operation takes).
    int Operations();

    // A clock the test moves (NowMs) instead of the real one: SetNowMs, then AdvanceMs.
    void SetNowMs(uint32_t now);
    void AdvanceMs(uint32_t ms);

    // The card's task (storage/io_queue.h) on a computer runs Run and Post at once; what asks to be woken later
    // (WakeIn: a settings file written a second after its change) waits for this, which runs the registered jobs as
    // the board's task would when that time comes (storage/io_queue_host.cpp).
    void RunIoJobs();
    // The shortest wake-up delay asked for since the last RunIoJobs (each in ms from when it was asked); -1 none.
    int64_t IoWakeInMs();

    // The lines the library logged (Warn) since Reset.
    const std::vector<std::string>& Warnings();
    // Blocks of the I/O RAM (AllocateIoBlock) not given back.
    int IoBlocksHeld();

}  // namespace CardenzaHAL::Storage::HostCard

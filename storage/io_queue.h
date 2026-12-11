#pragma once

// The card's own task: slow card work nobody may wait for (a settings file written a second after the last change, the
// free space counted, a log appended, an autosave), on one task below the UI, so a card that takes seconds to accept a
// write holds up nobody (CardenzaSynth's background task, generalised). It starts at the first Run or Post and ends
// after 10 s with nothing to do; its stack is CONFIG_CARDENZA_HAL_STORAGE_IO_STACK (menuconfig: CardenzaHAL > Storage),
// its priority CONFIG_CARDENZA_HAL_STORAGE_IO_PRIORITY.
//
// The jobs run one at a time, in order, never on two tasks at once. Card work belongs here, never on the audio task or
// in an interrupt (docs/SD-CARD.md "Rules for files").
//
// On a computer (tests, simulators: storage/io_queue_host.cpp) there is no task: Run and Post do the work at once,
// on the calling thread, and return true.

#include <cstdint>

namespace CardenzaHAL::Storage::Io {

    // Registers `job` (once; up to 8 jobs) and wakes the task, which calls every registered job in turn (again when
    // woken while it was busy). A job returns at once when it has nothing to do. False when the task cannot be made
    // (no RAM for its stack) or 8 jobs are registered: the caller then does the work itself.
    bool Run(void (*job)());
    // One call of `fn(context)` on the task, after what was posted before (up to 16 waiting; nothing is allocated).
    // False when the queue is full or the task cannot be made: the caller does it itself, or later.
    bool Post(void (*fn)(void*), void* context);
    // Whether the caller is the task (the work runs inline on a computer: true inside it there).
    bool OnIoTask();
    // Wakes the task, which then calls the registered jobs, `delayMs` from now (the earliest of such requests wins):
    // for a job that has work later (a settings file is written a second after its last change).
    void WakeIn(uint32_t delayMs);

}  // namespace CardenzaHAL::Storage::Io

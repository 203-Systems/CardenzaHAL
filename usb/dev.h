#pragma once

#include <cstddef>
#include <cstdint>

#include "usb/dev_logic.h"

// The development channel's questions an extension answers itself (docs/usb-dev.md): the screenshots' SCREENSHOT,
// the system menu's and the presence service's parts of STATUS. The extension registers its handler when it
// starts; the channel (usb/dev.cpp) keeps the transport, the queue and the worker, and includes none of them. An
// extension that is not built or not started answers nothing: its questions say "off".
//
// For the HAL's extensions (and those built on it). The core modules (display, keyboard, system) never depend on
// USB: the channel reaches them through hooks/hooks.h's calls. Registering costs a slot of a fixed table, no heap.
namespace CardenzaHAL::USB::Dev {

// One answer, sent to the computer in messages as it is written, the way the question came.
class Answer {
  public:
    // Appends to the answer. False: it is over (the computer stopped reading, or sent CANCEL); stop.
    virtual bool Write(const void* data, std::size_t length) = 0;
    // The answer is complete. Without this (or Fail) the computer hears "no answer".
    virtual bool Finish() = 0;
    // The answer is this error instead (nothing written yet, or what was written is dropped by the computer).
    virtual bool Fail(const char* text) = 0;
    // Neither finished nor failed yet.
    virtual bool Ok() const = 0;
    // The computer sent CANCEL: a long answer stops between its steps.
    virtual bool Cancelled() const = 0;
    // Asked as a word on the serial port (no arguments; one line back).
    virtual bool FromSerialWord() const = 0;

  protected:
    ~Answer() = default;
};

// JSON straight into an answer (Json in usb/dev_logic.h).
struct AnswerSink {
    Answer& answer;
    bool operator()(const char* text, std::size_t length) { return answer.Write(text, length); }
};
using Writer = Json<AnswerSink>;

// Answers one question: `args` are its arguments (`length` bytes, ARG's included). Runs on the channel's worker
// task (priority 1, a 6 KB stack, one question at a time).
using Handler = void (*)(Answer& answer, const uint8_t* args, std::size_t length);
// Lets go of what the handler holds for the computer (keys it pressed): at CANCEL, when the computer is gone
// and when the worker ends. Any task (the USB task's too): keep it short.
using LetGo = void (*)();

// From now on `op` (Op, usb/dev_logic.h) is answered by `handler`; again for the same op replaces it. False:
// an op the channel answers itself (HELLO, INFO, the settings, ...), or the table's 8 slots are taken. Any task.
bool Register(Op op, Handler handler, LetGo letGo = nullptr);
// Someone answers `op`.
bool Registered(Op op);

// STATUS's parts an extension writes: the part's value, after its key (an object, or null). A part nobody
// registered says what a firmware without the extension says: the menu disabled, presence null.
enum class StatusPart : uint8_t { Menu, Presence, kCount };
using StatusWriter = void (*)(Writer& json);
void RegisterStatus(StatusPart part, StatusWriter writer);

}  // namespace CardenzaHAL::USB::Dev

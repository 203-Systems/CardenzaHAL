#pragma once

// What storage/files.cpp shares with the library's other parts (settings_file.cpp, save_slots.cpp). Internal to the HAL.

#include <string>

#include "storage/files.h"

namespace CardenzaHAL::Storage::detail {

    // Whether `path` (resolved) may be used now: a path on the card needs a card mounted and not lent.
    Error PathAccess(const std::string& path);
    // An operation on `path` failed with `errnoValue`: its Error, the card asked whether it still answers when it
    // was the card's fault (CardLost when it does not), and LastFailure updated.
    Error PathFailed(const std::string& path, int errnoValue);

}  // namespace CardenzaHAL::Storage::detail

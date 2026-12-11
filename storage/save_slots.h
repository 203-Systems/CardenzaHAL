#pragma once

// Numbered save slots for games and tools (docs/SD-CARD.md, "Save slots"): each slot is two copies on the card, and a
// save overwrites the older one, so the power going during a save damages only the copy being written and a load
// takes the newest copy whose checks pass. No renames: a slot's files never change names.
//
//   CardenzaHAL::Storage::SaveSlots saves("slot", 3, kSaveFormat);   // Saves/slot-1.a.sav ... slot-3.b.sav
//   saves.Save(0, &game, sizeof(game), "LEVEL 4");
//   uint32_t size = 0, format = 0;
//   if (saves.Load(0, &game, sizeof(game), &size, &format) == Error::None && format == kSaveFormat) ...
//
// A copy: a 64-byte header, then the payload. The header, little-endian:
//   0  "CZSV"            4   header version (1)     6  header size (64)    8  app format (the caller's)
//   12 sequence          16  payload bytes          20 payload CRC-32      24 title, 32 bytes, NUL-padded
//   56 header CRC-32 (over the 64 bytes with this field 0)                 60 reserved (0)
// CRC-32 is IEEE 802.3's (zlib's crc32). A save takes the highest sequence of the slot's valid copies plus one.
//
// Any task but the audio task or an interrupt; a save of a few KB is fine on the UI's. One object a set of slots.

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "storage/files.h"

namespace CardenzaHAL::Storage {

    struct SlotInfo {
        uint8_t slot = 0;          // 0 .. slots - 1
        bool used = false;         // a copy with a valid header is there
        uint32_t sequence = 0;     // the newest valid copy's
        uint32_t bytes = 0;        // its payload's size
        uint32_t appFormat = 0;    // the format it was saved with
        char title[32] = {};       // NUL-terminated
    };

    class SaveSlots {
    public:
        static constexpr std::size_t kHeaderBytes = 64;
        static constexpr std::size_t kMaxTitle = 31;

        // Slots 0 .. slots - 1 in `folder` (as storage/files.h takes paths; default Saves/ in the firmware's folder),
        // files <base>-<slot + 1>.a.sav and .b.sav. `appFormat` is the caller's own data version, saved with each copy.
        explicit SaveSlots(std::string_view base = "slot", uint8_t slots = 3, uint32_t appFormat = 1, std::string_view folder = "Saves");

        uint8_t Slots() const { return slots_; }
        // The headers of the first `count` slots into out[0 .. count - 1] (64 bytes read a copy; the payloads are not
        // checked: Load does that).
        Error List(SlotInfo* out, uint8_t count) const;
        // Saves `size` bytes as the slot's newest copy (its folder made if missing). `title` (at most 31 characters
        // kept) is for a list of slots.
        Error Save(uint8_t slot, const void* data, uint32_t size, std::string_view title = {});
        // The newest copy whose header and payload check: NotFound when the slot is empty, BadData when no copy checks,
        // TooLarge when it does not fit `capacity`. `size` and `appFormat` (when given) say what was loaded.
        Error Load(uint8_t slot, void* buffer, uint32_t capacity, uint32_t* size = nullptr, uint32_t* appFormat = nullptr) const;
        // Removes both copies, the older first (a cut in between leaves the slot as it was saved last).
        Error Erase(uint8_t slot);

        // The path of a slot's copy (0: .a, 1: .b), resolved.
        std::string CopyPath(uint8_t slot, int copy) const;

    private:
        std::string folder_;
        std::string base_;
        uint8_t slots_ = 3;
        uint32_t appFormat_ = 1;
    };

    // CRC-32 (IEEE 802.3, zlib's): `crc` is the value so far (0 to start).
    uint32_t Crc32(const void* data, std::size_t size, uint32_t crc = 0);

}  // namespace CardenzaHAL::Storage

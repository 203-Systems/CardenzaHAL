#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

// The frames of Now (net/now.h) as bytes. Pure (no ESP-IDF): tested in tests/now_test.cpp.
//
// Every ESP-NOW device in range on the same channel hears a broadcast, so a frame starts with 8 bytes that say
// whose it is: 'C' 'N', the header's version (1), a reserved 0, and the group's hash (FNV-1a, 32 bits,
// little-endian). A frame of another group is dropped before it takes room in the queue. The hash sorts frames,
// it protects nothing: anyone may send it.
namespace CardenzaHAL::Now::Logic {

    inline constexpr std::size_t kFrameBytes = 250;  // ESP-NOW 1.0 (ESP-IDF 5.3); 2.0 devices take them too
    inline constexpr std::size_t kHeaderBytes = 8;
    inline constexpr uint8_t kHeaderVersion = 1;
    inline constexpr uint8_t kFirstChannel = 1;
    inline constexpr uint8_t kLastChannel = 13;

    inline uint32_t GroupHash(const char* name)
    {
        uint32_t hash = 2166136261u;
        for (; name != nullptr && *name != '\0'; ++name) hash = (hash ^ static_cast<uint8_t>(*name)) * 16777619u;
        return hash;
    }

    inline bool ValidChannel(uint8_t channel)
    {
        return channel >= kFirstChannel && channel <= kLastChannel;
    }

    // The most data one frame carries.
    inline constexpr std::size_t MaxData(bool raw)
    {
        return raw ? kFrameBytes : kFrameBytes - kHeaderBytes;
    }

    // Writes the frame for `data` into `frame`; its length, 0 when there is no data or too much.
    inline std::size_t Pack(bool raw, uint32_t group, const void* data, std::size_t length, uint8_t (&frame)[kFrameBytes])
    {
        if (data == nullptr || length == 0 || length > MaxData(raw)) return 0;
        std::size_t at = 0;
        if (!raw)
        {
            const uint8_t header[kHeaderBytes] = {'C', 'N', kHeaderVersion, 0,
                                                  static_cast<uint8_t>(group), static_cast<uint8_t>(group >> 8),
                                                  static_cast<uint8_t>(group >> 16), static_cast<uint8_t>(group >> 24)};
            std::memcpy(frame, header, sizeof(header));
            at = sizeof(header);
        }
        std::memcpy(frame + at, data, length);
        return at + length;
    }

    // Where a received frame's data starts; false: not this group's (or longer than a frame can be).
    inline bool Unpack(bool raw, uint32_t group, const uint8_t* frame, std::size_t length, const uint8_t*& data,
                       std::size_t& dataLength)
    {
        if (frame == nullptr || length == 0 || length > kFrameBytes) return false;
        std::size_t at = 0;
        if (!raw)
        {
            if (length <= kHeaderBytes || frame[0] != 'C' || frame[1] != 'N' || frame[2] != kHeaderVersion) return false;
            const uint32_t theirs = static_cast<uint32_t>(frame[4]) | static_cast<uint32_t>(frame[5]) << 8 |
                                    static_cast<uint32_t>(frame[6]) << 16 | static_cast<uint32_t>(frame[7]) << 24;
            if (theirs != group) return false;
            at = kHeaderBytes;
        }
        data = frame + at;
        dataLength = length - at;
        return true;
    }

}  // namespace CardenzaHAL::Now::Logic

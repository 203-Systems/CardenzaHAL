// storage/save_slots.h: two copies a slot, the older one overwritten in place; no renames.

#include "storage/save_slots.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <fcntl.h>

#include "storage/internal/card.h"
#include "storage/internal/files_internal.h"

namespace CardenzaHAL::Storage {

namespace {

constexpr char kMagic[4] = {'C', 'Z', 'S', 'V'};
constexpr uint16_t kHeaderVersion = 1;
constexpr std::size_t kTitleOffset = 24;
constexpr std::size_t kHeaderCrcOffset = 56;

void Put16(uint8_t* at, uint16_t value)
{
    at[0] = static_cast<uint8_t>(value);
    at[1] = static_cast<uint8_t>(value >> 8);
}

void Put32(uint8_t* at, uint32_t value)
{
    for (int i = 0; i < 4; ++i) at[i] = static_cast<uint8_t>(value >> (8 * i));
}

uint16_t Get16(const uint8_t* at)
{
    return static_cast<uint16_t>(at[0] | (at[1] << 8));
}

uint32_t Get32(const uint8_t* at)
{
    return static_cast<uint32_t>(at[0]) | (static_cast<uint32_t>(at[1]) << 8) | (static_cast<uint32_t>(at[2]) << 16) |
           (static_cast<uint32_t>(at[3]) << 24);
}

uint32_t HeaderCrc(const uint8_t* header)
{
    uint8_t copy[SaveSlots::kHeaderBytes];
    std::memcpy(copy, header, sizeof(copy));
    Put32(copy + kHeaderCrcOffset, 0);
    return Crc32(copy, sizeof(copy));
}

struct Copy {
    bool valid = false;  // its header checks
    uint32_t sequence = 0;
    uint32_t bytes = 0;
    uint32_t payloadCrc = 0;
    uint32_t appFormat = 0;
    char title[32] = {};
};

// Reads and checks a copy's header. NotFound when the file is not there; None with `copy.valid` false for a damaged one.
Error ReadHeader(const std::string& path, Copy& copy)
{
    copy = Copy{};
    const Error access = detail::PathAccess(path);
    if (access != Error::None) return access;
    const int fd = detail::Ops().open(path.c_str(), O_RDONLY, 0);
    if (fd < 0)
    {
        const int code = errno;
        if (code == ENOENT || code == ENOTDIR) return Error::NotFound;
        return detail::PathFailed(path, code);
    }
    uint8_t header[SaveSlots::kHeaderBytes];
    std::size_t got = 0;
    Error error = Error::None;
    while (got < sizeof(header))
    {
        const ssize_t n = detail::Ops().read(fd, header + got, sizeof(header) - got);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) error = detail::PathFailed(path, errno);
        if (n <= 0) break;
        got += static_cast<std::size_t>(n);
    }
    struct stat info {};
    const bool sized = detail::Ops().fstat(fd, &info) == 0;
    detail::Ops().close(fd);
    if (error != Error::None) return error;
    if (got < sizeof(header) || !sized) return Error::None;  // a copy cut short: not valid
    if (std::memcmp(header, kMagic, 4) != 0 || Get16(header + 4) != kHeaderVersion || Get16(header + 6) != SaveSlots::kHeaderBytes ||
        Get32(header + kHeaderCrcOffset) != HeaderCrc(header))
        return Error::None;
    copy.appFormat = Get32(header + 8);
    copy.sequence = Get32(header + 12);
    copy.bytes = Get32(header + 16);
    copy.payloadCrc = Get32(header + 20);
    std::memcpy(copy.title, header + kTitleOffset, 32);
    copy.title[31] = '\0';
    // The payload is all there (a save cut after its header leaves it short).
    copy.valid = static_cast<uint64_t>(info.st_size) >= SaveSlots::kHeaderBytes + static_cast<uint64_t>(copy.bytes);
    return Error::None;
}

// Reads a copy's payload into `buffer` and checks it.
Error ReadPayload(const std::string& path, const Copy& copy, void* buffer)
{
    const int fd = detail::Ops().open(path.c_str(), O_RDONLY, 0);
    if (fd < 0) return detail::PathFailed(path, errno);
    uint8_t skip[SaveSlots::kHeaderBytes];
    auto* into = static_cast<uint8_t*>(buffer);
    std::size_t got = 0;
    Error error = Error::None;
    // The header first (no lseek in the library's calls), then the payload straight into the caller's buffer.
    const std::size_t total = SaveSlots::kHeaderBytes + copy.bytes;
    while (got < total)
    {
        const bool inHeader = got < SaveSlots::kHeaderBytes;
        uint8_t* at = inHeader ? skip + got : into + (got - SaveSlots::kHeaderBytes);
        const std::size_t want = inHeader ? SaveSlots::kHeaderBytes - got : total - got;
        const ssize_t n = detail::Ops().read(fd, at, want);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) error = detail::PathFailed(path, errno);
        if (n <= 0) break;
        got += static_cast<std::size_t>(n);
    }
    detail::Ops().close(fd);
    if (error != Error::None) return error;
    if (got < total || Crc32(buffer, copy.bytes) != copy.payloadCrc) return Error::BadData;
    return Error::None;
}

}  // namespace

uint32_t Crc32(const void* data, std::size_t size, uint32_t crc)
{
    // A table of 16: a nibble at a time (64 bytes of flash instead of 1 KB; saves are small).
    static constexpr uint32_t kTable[16] = {0x00000000, 0x1DB71064, 0x3B6E20C8, 0x26D930AC, 0x76DC4190, 0x6B6B51F4,
                                            0x4DB26158, 0x5005713C, 0xEDB88320, 0xF00F9344, 0xD6D6A3E8, 0xCB61B38C,
                                            0x9B64C2B0, 0x86D3D2D4, 0xA00AE278, 0xBDBDF21C};
    const auto* bytes = static_cast<const uint8_t*>(data);
    crc = ~crc;
    for (std::size_t i = 0; i < size; ++i)
    {
        crc ^= bytes[i];
        crc = (crc >> 4) ^ kTable[crc & 15];
        crc = (crc >> 4) ^ kTable[crc & 15];
    }
    return ~crc;
}

SaveSlots::SaveSlots(std::string_view base, uint8_t slots, uint32_t appFormat, std::string_view folder)
    : folder_(folder), base_(base), slots_(slots), appFormat_(appFormat)
{
}

std::string SaveSlots::CopyPath(uint8_t slot, int copy) const
{
    return Files::Join(Files::Resolve(folder_), base_ + "-" + std::to_string(slot + 1) + (copy == 0 ? ".a.sav" : ".b.sav"));
}

Error SaveSlots::List(SlotInfo* out, uint8_t count) const
{
    for (uint8_t slot = 0; slot < count; ++slot)
    {
        SlotInfo info;
        info.slot = slot;
        if (slot < slots_)
        {
            for (int index = 0; index < 2; ++index)
            {
                Copy copy;
                const Error error = ReadHeader(CopyPath(slot, index), copy);
                if (error != Error::None && error != Error::NotFound) return error;
                if (!copy.valid || (info.used && copy.sequence <= info.sequence)) continue;
                info.used = true;
                info.sequence = copy.sequence;
                info.bytes = copy.bytes;
                info.appFormat = copy.appFormat;
                std::memcpy(info.title, copy.title, sizeof(info.title));
            }
        }
        out[slot] = info;
    }
    return Error::None;
}

Error SaveSlots::Save(uint8_t slot, const void* data, uint32_t size, std::string_view title)
{
    if (slot >= slots_ || (data == nullptr && size > 0) || !Files::IsValidName(base_ + "-1.a.sav")) return Error::BadName;
    const std::string paths[2] = {CopyPath(slot, 0), CopyPath(slot, 1)};
    Error error = detail::PathAccess(paths[0]);
    if (error != Error::None) return error;
    Files::FileGuard first(paths[0]);
    Files::FileGuard second(paths[1]);
    if (!first.Held() || !second.Held()) return Error::Busy;
    Copy copies[2];
    for (int index = 0; index < 2; ++index)
    {
        error = ReadHeader(paths[index], copies[index]);
        if (error != Error::None && error != Error::NotFound) return error;
    }
    // The copy to overwrite: a damaged or missing one, else the older one.
    int target = 0;
    if (copies[0].valid && copies[1].valid) target = copies[0].sequence <= copies[1].sequence ? 0 : 1;
    else if (copies[0].valid) target = 1;
    const uint32_t sequence = std::max(copies[0].valid ? copies[0].sequence : 0u, copies[1].valid ? copies[1].sequence : 0u) + 1;
    error = Files::MakeFolders(Files::Resolve(folder_));
    if (error != Error::None) return error;
    uint64_t oldSize = 0;
    (void)Files::Stat(paths[target], &oldSize);
    if (kHeaderBytes + size > oldSize && (error = detail::Room(kHeaderBytes + size - oldSize, false)) != Error::None) return error;

    uint8_t header[kHeaderBytes] = {};
    std::memcpy(header, kMagic, 4);
    Put16(header + 4, kHeaderVersion);
    Put16(header + 6, kHeaderBytes);
    Put32(header + 8, appFormat_);
    Put32(header + 12, sequence);
    Put32(header + 16, size);
    Put32(header + 20, Crc32(data, size));
    if (!title.empty()) std::memcpy(header + kTitleOffset, title.data(), std::min(title.size(), kMaxTitle));
    Put32(header + kHeaderCrcOffset, HeaderCrc(header));

    const std::string& path = paths[target];
    const int fd = detail::Ops().open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return detail::PathFailed(path, errno);
    int code = 0;
    const auto writeAll = [&](const void* from, std::size_t bytes) {
        const auto* at = static_cast<const uint8_t*>(from);
        while (code == 0 && bytes > 0)
        {
            const ssize_t n = detail::Ops().write(fd, at, bytes);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) code = n == 0 ? ENOSPC : errno;
            else
            {
                at += n;
                bytes -= static_cast<std::size_t>(n);
            }
        }
    };
    writeAll(header, sizeof(header));
    if (size > 0) writeAll(data, size);
    if (code == 0 && detail::Ops().fsync(fd) != 0) code = errno;
    if (detail::Ops().close(fd) != 0 && code == 0) code = errno;
    if (code != 0) return detail::PathFailed(path, code);
    detail::SpaceChanged(static_cast<int64_t>(kHeaderBytes + size) - static_cast<int64_t>(oldSize));
    return Error::None;
}

Error SaveSlots::Load(uint8_t slot, void* buffer, uint32_t capacity, uint32_t* size, uint32_t* appFormat) const
{
    if (size != nullptr) *size = 0;
    if (slot >= slots_) return Error::BadName;
    const std::string paths[2] = {CopyPath(slot, 0), CopyPath(slot, 1)};
    Copy copies[2];
    bool any = false;
    for (int index = 0; index < 2; ++index)
    {
        const Error error = ReadHeader(paths[index], copies[index]);
        if (error == Error::NotFound) continue;
        if (error != Error::None) return error;
        any = true;
    }
    if (!any) return Error::NotFound;
    // The newest first; the other when the newest's payload does not check.
    const int newest = copies[1].valid && (!copies[0].valid || copies[1].sequence > copies[0].sequence) ? 1 : 0;
    for (const int index : {newest, 1 - newest})
    {
        const Copy& copy = copies[index];
        if (!copy.valid) continue;
        // Never an older save because the newest does not fit: the caller's buffer is too small.
        if (copy.bytes > capacity) return Error::TooLarge;
        const Error error = ReadPayload(paths[index], copy, buffer);
        if (error == Error::BadData) continue;
        if (error != Error::None) return error;
        if (size != nullptr) *size = copy.bytes;
        if (appFormat != nullptr) *appFormat = copy.appFormat;
        return Error::None;
    }
    return Error::BadData;
}

Error SaveSlots::Erase(uint8_t slot)
{
    if (slot >= slots_) return Error::BadName;
    const std::string paths[2] = {CopyPath(slot, 0), CopyPath(slot, 1)};
    Error error = detail::PathAccess(paths[0]);
    if (error != Error::None) return error;
    Copy copies[2];
    for (int index = 0; index < 2; ++index)
    {
        error = ReadHeader(paths[index], copies[index]);
        if (error != Error::None && error != Error::NotFound) return error;
    }
    // The older (or damaged) copy first: cut in between, the slot is still its last save.
    const int newest = copies[1].valid && (!copies[0].valid || copies[1].sequence > copies[0].sequence) ? 1 : 0;
    for (const int index : {1 - newest, newest})
    {
        error = Files::RemoveFile(paths[index]);
        if (error != Error::None) return error;
    }
    return Error::None;
}

}  // namespace CardenzaHAL::Storage

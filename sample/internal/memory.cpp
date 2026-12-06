// The library's memory (the pools and their floors, the work heap) and the file's bytes (the bounce block).
// Pure (no ESP-IDF).

#include <algorithm>
#include <cstring>

#include "sample/internal/decoding.h"

namespace CardenzaHAL::Sample {

bool MemorySource::Read(uint64_t offset, void* destination, std::size_t bytes, std::size_t& got)
{
    got = 0;
    if (offset >= bytes_) return true;
    got = static_cast<std::size_t>(std::min<uint64_t>(bytes, bytes_ - offset));
    std::memcpy(destination, data_ + offset, got);
    return true;
}

}  // namespace CardenzaHAL::Sample

namespace CardenzaHAL::Sample::Internal {

bool Room(Heaps& heaps, Heap heap, std::size_t bytes, std::size_t floor)
{
    if (heaps.TotalBytes(heap) == 0) return false;
    const std::size_t free = heaps.FreeBytes(heap);
    if (free < bytes || free - bytes < floor) return false;
    return heaps.LargestBlock(heap) >= bytes;
}

Error AllocateBlock(Heaps& heaps, const Work& work, Pool pool, std::size_t bytes, void*& block, Pool& placed)
{
    block = nullptr;
    if (bytes == 0) bytes = 1;
    if (pool == Pool::Any) pool = heaps.TotalBytes(Heap::Psram) > 0 ? Pool::Psram : Pool::Internal;
    switch (pool)
    {
    case Pool::Psram:
        if (Room(heaps, Heap::Psram, bytes, work.psramFloor)) block = heaps.Allocate(Heap::Psram, bytes);
        break;
    case Pool::Internal:
        if (Room(heaps, Heap::Internal, bytes, work.internalFloor)) block = heaps.Allocate(Heap::Internal, bytes);
        break;
    case Pool::Allocator:
        if (work.allocator == nullptr) return Error::BadArgument;
        block = work.allocator->Allocate(bytes);
        break;
    default:
        return Error::BadArgument;
    }
    if (block == nullptr) return Error::NoMemory;
    placed = pool;
    return Error::None;
}

void FreeBlock(Heaps& heaps, Allocator* allocator, Pool placed, void* block)
{
    if (block == nullptr) return;
    if (placed == Pool::Allocator)
    {
        if (allocator != nullptr) allocator->Free(block);
    }
    else if (placed == Pool::Psram || placed == Pool::Internal)
        heaps.Free(block);
}

// ---- WorkHeap ------------------------------------------------------------------------------------------------

namespace {
// In front of every block of the work heap: its size and where it went. 16 bytes keep the block as aligned as the
// heap's own (doubles and the decoders' 64-bit fields on a host).
struct alignas(16) BlockHeader {
    std::size_t bytes;
    Pool placed;
};
static_assert(sizeof(BlockHeader) == 16, "work blocks stay 16-byte aligned");
}  // namespace

void* WorkHeap::Allocate(std::size_t bytes)
{
    if (heaps_ == nullptr || bytes > SIZE_MAX - sizeof(BlockHeader)) return nullptr;
    void* block = nullptr;
    Pool placed = Pool::Any;
    if (AllocateBlock(*heaps_, work_, work_.workPool, bytes + sizeof(BlockHeader), block, placed) != Error::None)
    {
        outOfMemory_ = true;
        return nullptr;
    }
    auto* header = static_cast<BlockHeader*>(block);
    header->bytes = bytes;
    header->placed = placed;
    inUse_ += bytes;
    peak_ = std::max(peak_, inUse_);
    return header + 1;
}

void WorkHeap::Free(void* block)
{
    if (block == nullptr) return;
    auto* header = static_cast<BlockHeader*>(block) - 1;
    inUse_ -= std::min(inUse_, header->bytes);
    FreeBlock(*heaps_, work_.allocator, header->placed, header);
}

void* WorkHeap::Reallocate(void* block, std::size_t bytes)
{
    if (block == nullptr) return Allocate(bytes);
    if (bytes == 0)
    {
        Free(block);
        return nullptr;
    }
    const std::size_t old = (static_cast<BlockHeader*>(block) - 1)->bytes;
    if (bytes <= old) return block;
    void* grown = Allocate(bytes);
    if (grown == nullptr) return nullptr;
    std::memcpy(grown, block, old);
    Free(block);
    return grown;
}

// ---- Bytes ---------------------------------------------------------------------------------------------------

void Bytes::Begin(Source& source, uint8_t* bounce, std::size_t capacity)
{
    source_ = &source;
    direct_ = source.Data();
    bounce_ = bounce;
    capacity_ = capacity & ~(kSector - 1);
    size_ = source.Size();
    windowStart_ = 0;
    windowBytes_ = 0;
    cursor_ = 0;
    failed_ = false;
}

Error Bytes::Peek(uint64_t offset, std::size_t want, const uint8_t*& data, std::size_t& available)
{
    data = nullptr;
    available = 0;
    if (offset >= size_) return Error::None;
    const uint64_t left = size_ - offset;
    if (direct_ != nullptr)
    {
        data = direct_ + offset;
        available = static_cast<std::size_t>(std::min<uint64_t>(left, SIZE_MAX));
        return Error::None;
    }
    want = std::min(want, MaxPeek());
    if (offset >= windowStart_ && offset < windowStart_ + windowBytes_)
    {
        const std::size_t have = static_cast<std::size_t>(windowStart_ + windowBytes_ - offset);
        if (have >= want || have >= left)
        {
            data = bounce_ + (offset - windowStart_);
            available = have;
            return Error::None;
        }
    }
    // A refill: whole sectors from the sector the offset is in, as many as the block holds.
    const uint64_t start = offset & ~static_cast<uint64_t>(kSector - 1);
    const std::size_t asked = static_cast<std::size_t>(std::min<uint64_t>(capacity_, size_ - start));
    std::size_t got = 0;
    windowBytes_ = 0;
    if (!source_->Read(start, bounce_, asked, got))
    {
        failed_ = true;
        return Error::ReadFailed;
    }
    windowStart_ = start;
    windowBytes_ = std::min(got, asked);
    const std::size_t skip = static_cast<std::size_t>(offset - start);
    if (windowBytes_ <= skip) return Error::None;  // the file is shorter than it said
    data = bounce_ + skip;
    available = windowBytes_ - skip;
    return Error::None;
}

Error Bytes::ReadExact(uint64_t offset, void* destination, std::size_t bytes)
{
    auto* out = static_cast<uint8_t*>(destination);
    while (bytes > 0)
    {
        const uint8_t* data = nullptr;
        std::size_t available = 0;
        const Error error = Peek(offset, bytes, data, available);
        if (error != Error::None) return error;
        if (available == 0) return Error::Truncated;
        const std::size_t n = std::min(available, bytes);
        std::memcpy(out, data, n);
        out += n;
        offset += n;
        bytes -= n;
    }
    return Error::None;
}

std::size_t Bytes::Read(void* destination, std::size_t bytes)
{
    auto* out = static_cast<uint8_t*>(destination);
    std::size_t done = 0;
    while (done < bytes)
    {
        const uint8_t* data = nullptr;
        std::size_t available = 0;
        if (Peek(cursor_, bytes - done, data, available) != Error::None || available == 0) break;
        const std::size_t n = std::min(available, bytes - done);
        std::memcpy(out + done, data, n);
        done += n;
        cursor_ += n;
    }
    return done;
}

bool Bytes::Seek(int64_t offset, int origin)
{
    int64_t base = 0;
    if (origin == 1) base = static_cast<int64_t>(cursor_);
    else if (origin == 2) base = static_cast<int64_t>(size_);
    const int64_t target = base + offset;
    if (target < 0 || static_cast<uint64_t>(target) > size_) return false;
    cursor_ = static_cast<uint64_t>(target);
    return true;
}

}  // namespace CardenzaHAL::Sample::Internal

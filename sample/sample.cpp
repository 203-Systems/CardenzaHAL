// sample/sample.h: the board's heaps (heap_caps), paths below the firmware's folder, files on the card.

#include "sample/sample.h"

#include <memory>
#include <new>

#include "esp_cpu.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "storage/app_dir.h"
#include "storage/files.h"
#include "storage/storage.h"

namespace CardenzaHAL::Sample {

namespace {

uint32_t Caps(Heap heap)
{
    switch (heap)
    {
    case Heap::Psram: return MALLOC_CAP_SPIRAM;
    case Heap::Internal: return MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    default: return MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT;
    }
}

class BoardHeapsImpl final : public Heaps {
public:
    std::size_t TotalBytes(Heap heap) override { return heap_caps_get_total_size(Caps(heap)); }
    std::size_t FreeBytes(Heap heap) override { return heap_caps_get_free_size(Caps(heap)); }
    std::size_t LargestBlock(Heap heap) override { return heap_caps_get_largest_free_block(Caps(heap)); }
    void* Allocate(Heap heap, std::size_t bytes) override { return heap_caps_malloc(bytes, Caps(heap)); }
    void Free(void* block) override { heap_caps_free(block); }
    // The stack grows down from its end to pxTaskGetStackStart: what is left is the stack pointer's distance from it.
    std::size_t StackLeft() override
    {
        constexpr uintptr_t kLargestStack = 256 * 1024;
        TaskHandle_t task = xTaskGetCurrentTaskHandle();
        if (task == nullptr) return SIZE_MAX;
        const auto bottom = reinterpret_cast<uintptr_t>(pxTaskGetStackStart(task));
        const auto sp = reinterpret_cast<uintptr_t>(esp_cpu_get_sp());
        // Not on the task's own stack (a stack of the firmware's, esp_execute_shared_stack_function): unknown.
        if (bottom == 0 || sp <= bottom || sp - bottom > kLargestStack) return SIZE_MAX;
        return static_cast<std::size_t>(sp - bottom);
    }
};

bool OnCard(const std::string& path)
{
    const std::string_view mount = Storage::kMountPoint;
    return path.compare(0, mount.size(), mount) == 0 && (path.size() == mount.size() || path[mount.size()] == '/');
}

// Transcode's output: the new file of a Storage::Files::AtomicWriter (written at the offsets the transcoder asks for:
// the header first, the samples in order, the header again at the end).
class AtomicFileWriter final : public Writer {
public:
    explicit AtomicFileWriter(Storage::Files::AtomicWriter& file) : file_(file) {}
    bool Write(uint64_t offset, const void* data, std::size_t bytes) override
    {
        return file_.WriteAt(offset, data, bytes) == Storage::Error::None;
    }

private:
    Storage::Files::AtomicWriter& file_;
};

// The path resolved, and NoCard when it is on a card that is not there.
Error Where(const char* path, std::string& resolved)
{
    if (path == nullptr || path[0] == '\0') return Error::BadArgument;
    resolved = ResolvePath(path);
    if (OnCard(resolved) && !Storage::IsMounted()) return Error::NoCard;
    return Error::None;
}

}  // namespace

Heaps& BoardHeaps()
{
    static BoardHeapsImpl heaps;
    return heaps;
}

std::string ResolvePath(std::string_view path)
{
    if (!path.empty() && path.front() == '/') return std::string(path);
    return Storage::AppPath(path);
}

Error Probe(const char* path, Info& info, const ProbeOptions& options)
{
    info = Info{};
    std::string resolved;
    Error error = Where(path, resolved);
    if (error != Error::None) return error;
    FileSource file;
    error = file.Open(resolved.c_str());
    if (error != Error::None) return error;
    return Probe(file, BoardHeaps(), info, options);
}

Error Load(const char* path, Sample& sample, const LoadOptions& options)
{
    sample.Reset();
    std::string resolved;
    Error error = Where(path, resolved);
    if (error != Error::None) return error;
    FileSource file;
    error = file.Open(resolved.c_str());
    if (error != Error::None) return error;
    return Load(file, BoardHeaps(), sample, options);
}

Error Open(const char* path, Stream& stream, const StreamOptions& options)
{
    stream.Close();
    std::string resolved;
    Error error = Where(path, resolved);
    if (error != Error::None) return error;
    std::unique_ptr<FileSource> file(new (std::nothrow) FileSource());
    if (file == nullptr) return Error::NoMemory;
    error = file->Open(resolved.c_str());
    if (error != Error::None) return error;
    return stream.Open(std::move(file), BoardHeaps(), options);
}

Error Transcode(const char* from, const char* to, const TranscodeOptions& options, TranscodeResult* result)
{
    if (result != nullptr) *result = TranscodeResult{};
    std::string source;
    std::string target;
    Error error = Where(from, source);
    if (error == Error::None) error = Where(to, target);
    if (error != Error::None) return error;
    // The new file goes to <to>.tmp and takes its name only once it is whole and synced; the old one stays <to> (or
    // <to>.bak for the moment between the two renames) until then (storage/files.h, the card's file scheme).
    Storage::Files::AtomicWriter output;
    switch (output.Begin(target))
    {
    case Storage::Error::None: break;
    case Storage::Error::NoCard:
    case Storage::Error::Lent:
    case Storage::Error::CardLost: return Error::NoCard;
    case Storage::Error::BadName: return Error::BadArgument;
    case Storage::Error::Full: return Error::WriteFailed;
    default: return Error::OpenFailed;
    }
    {
        // Closed before the new file takes the name: `from` may be `to`, and FAT renames no open file.
        FileSource file;
        error = file.Open(source.c_str());
        if (error != Error::None) return error;
        AtomicFileWriter writer(output);
        error = Transcode(file, writer, BoardHeaps(), options, result);
    }
    if (error != Error::None) return error;  // `output` removes <to>.tmp as it goes
    return output.Commit() == Storage::Error::None ? Error::None : Error::WriteFailed;
}

}  // namespace CardenzaHAL::Sample

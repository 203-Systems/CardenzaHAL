// sample/sample.h: the board's heaps (heap_caps), paths below the firmware's folder, files on the card.

#include "sample/sample.h"

#include <cstdio>
#include <memory>
#include <new>
#include <unistd.h>

#include "esp_cpu.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "storage/app_dir.h"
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
    const std::string temporary = target + ".tmp";
    {
        FileSource file;
        error = file.Open(source.c_str());
        if (error != Error::None) return error;
        FileWriter writer;
        if (writer.Create(temporary.c_str()) != Error::None) return Error::OpenFailed;
        error = Transcode(file, writer, BoardHeaps(), options, result);
        if (error == Error::None && !writer.Sync()) error = Error::WriteFailed;
        if (!writer.Close() && error == Error::None) error = Error::WriteFailed;
    }
    if (error != Error::None)
    {
        ::unlink(temporary.c_str());
        return error;
    }
    ::unlink(target.c_str());  // FAT's rename does not replace a file
    // A rename that fails now leaves the new file as <to>.tmp rather than lose it too.
    if (std::rename(temporary.c_str(), target.c_str()) != 0) return Error::WriteFailed;
    return Error::None;
}

}  // namespace CardenzaHAL::Sample

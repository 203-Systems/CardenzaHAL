// storage/internal/card.h on a computer (storage/card_host.h): POSIX calls on a folder that stands for the card, with
// its state, a full card and a power cut made by the test.

#include "storage/card_host.h"

#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <unistd.h>

#include "storage/internal/card.h"

namespace CardenzaHAL::Storage::HostCard {

namespace {

struct State {
    std::string root;
    std::string appFolder;
    bool present = true;
    bool lent = false;
    bool answers = true;
    int answersAsked = 0;
    int64_t freeBytes = -1;
    int64_t writeLimit = -1;
    int cutAfter = -1;  // changes left before the power goes; -1 never
    bool cut = false;
    int operations = 0;
    bool fakeClock = false;
    uint32_t nowMs = 0;
    std::vector<std::string> warnings;
    int ioBlocks = 0;
};

State& S()
{
    static State state;
    return state;
}

bool OnCard(const char* path)
{
    const std::string& root = S().root;
    if (root.empty() || path == nullptr) return false;
    const std::string text = path;
    return text.compare(0, root.size(), root) == 0 && (text.size() == root.size() || text[root.size()] == '/');
}

// Whether a call on the card may go on: false (errno EIO) once the power is cut or the card is not there.
bool Live(bool onCard)
{
    if (!onCard) return true;
    if (S().cut || !S().present || S().lent)
    {
        errno = EIO;
        return false;
    }
    return true;
}

// A change on the card: counts it and cuts the power when its turn comes.
bool Change(bool onCard)
{
    if (!Live(onCard)) return false;
    if (!onCard) return true;
    if (S().cutAfter == 0)
    {
        S().cut = true;
        errno = EIO;
        return false;
    }
    if (S().cutAfter > 0) --S().cutAfter;
    ++S().operations;
    return true;
}

// Descriptors open on the card (a small table: tests open few files at once): 1 for reading, 2 for writing.
constexpr int kMaxFds = 256;
uint8_t g_cardFd[kMaxFds] = {};

bool FdOnCard(int fd)
{
    return fd >= 0 && fd < kMaxFds && g_cardFd[fd] != 0;
}

// How much of `bytes` the write limit lets through (0: the card is full).
std::size_t Allowed(std::size_t bytes)
{
    if (S().writeLimit < 0) return bytes;
    const std::size_t allowed = static_cast<std::size_t>(S().writeLimit) < bytes ? static_cast<std::size_t>(S().writeLimit) : bytes;
    S().writeLimit -= static_cast<int64_t>(allowed);
    return allowed;
}

int HostOpen(const char* path, int flags, int mode)
{
    const bool onCard = OnCard(path);
    const bool writes = (flags & (O_WRONLY | O_RDWR | O_CREAT | O_TRUNC | O_APPEND)) != 0;
    if (writes ? !Change(onCard) : !Live(onCard)) return -1;
    const int fd = ::open(path, flags, mode);
    if (fd >= 0 && fd < kMaxFds) g_cardFd[fd] = onCard ? (writes ? 2 : 1) : 0;
    return fd;
}

ssize_t HostRead(int fd, void* data, std::size_t bytes)
{
    if (!Live(FdOnCard(fd))) return -1;
    return ::read(fd, data, bytes);
}

ssize_t HostWrite(int fd, const void* data, std::size_t bytes)
{
    const bool onCard = FdOnCard(fd);
    if (!Change(onCard)) return -1;
    const std::size_t allowed = onCard ? Allowed(bytes) : bytes;
    if (allowed == 0 && bytes > 0)
    {
        errno = ENOSPC;
        return -1;
    }
    return ::write(fd, data, allowed);
}

ssize_t HostPwrite(int fd, const void* data, std::size_t bytes, off_t offset)
{
    const bool onCard = FdOnCard(fd);
    if (!Change(onCard)) return -1;
    return ::pwrite(fd, data, bytes, offset);
}

int HostFsync(int fd)
{
    if (!Change(FdOnCard(fd))) return -1;
    return 0;  // the computer's own cache is not the test's concern: what reached write() is kept
}

int HostClose(int fd)
{
    const bool onCard = FdOnCard(fd);
    // Closing a file written is a change (FAT writes its directory entry then); one only read is not.
    const bool live = fd >= 0 && fd < kMaxFds && g_cardFd[fd] == 2 ? Change(onCard) : Live(onCard);
    const int saved = errno;
    if (fd >= 0 && fd < kMaxFds) g_cardFd[fd] = 0;
    const int result = ::close(fd);
    if (!live)
    {
        errno = saved;
        return -1;
    }
    return result;
}

int HostRename(const char* from, const char* to)
{
    if (!Change(OnCard(from) || OnCard(to))) return -1;
    return std::rename(from, to);
}

int HostUnlink(const char* path)
{
    if (!Change(OnCard(path))) return -1;
    return ::unlink(path);
}

int HostMkdir(const char* path)
{
    if (!Change(OnCard(path))) return -1;
    return ::mkdir(path, 0775);
}

int HostRmdir(const char* path)
{
    if (!Change(OnCard(path))) return -1;
    return ::rmdir(path);
}

int HostStat(const char* path, struct stat* info)
{
    if (!Live(OnCard(path))) return -1;
    return ::stat(path, info);
}

int HostFstat(int fd, struct stat* info)
{
    if (!Live(FdOnCard(fd))) return -1;
    return ::fstat(fd, info);
}

}  // namespace

void Reset()
{
    S() = State{};
}

void SetRoot(const std::string& root)
{
    S().root = root;
    while (S().root.size() > 1 && S().root.back() == '/') S().root.pop_back();
}

const std::string& Root()
{
    return S().root;
}

void SetAppFolder(const std::string& folder)
{
    S().appFolder = folder;
}

void SetPresent(bool present)
{
    S().present = present;
}

void SetLent(bool lent)
{
    S().lent = lent;
}

void SetAnswers(bool answers)
{
    S().answers = answers;
}

int AnswersAsked()
{
    return S().answersAsked;
}

void SetFreeBytes(int64_t bytes)
{
    S().freeBytes = bytes;
}

int64_t FreeBytes()
{
    return S().freeBytes;
}

void SetWriteLimit(int64_t bytes)
{
    S().writeLimit = bytes;
}

void CutPowerAfter(int operations)
{
    S().cutAfter = operations;
    S().cut = false;
}

void RestorePower()
{
    S().cutAfter = -1;
    S().cut = false;
}

bool PowerCut()
{
    return S().cut;
}

int Operations()
{
    return S().operations;
}

void SetNowMs(uint32_t now)
{
    S().fakeClock = true;
    S().nowMs = now;
}

void AdvanceMs(uint32_t ms)
{
    S().fakeClock = true;
    S().nowMs += ms;
}

const std::vector<std::string>& Warnings()
{
    return S().warnings;
}

int IoBlocksHeld()
{
    return S().ioBlocks;
}

}  // namespace CardenzaHAL::Storage::HostCard

namespace CardenzaHAL::Storage::detail {

using namespace HostCard;

const FileOps& Ops()
{
    static const FileOps ops{HostOpen, HostRead, HostWrite, HostPwrite, HostFsync, HostClose,
                             HostRename, HostUnlink, HostMkdir, HostRmdir, HostStat, HostFstat};
    return ops;
}

std::string CardRoot()
{
    return S().root;
}

Error CardAccess()
{
    if (S().lent) return Error::Lent;
    return S().present ? Error::None : Error::NoCard;
}

bool CardAnswers()
{
    ++S().answersAsked;
    if (S().cut || !S().answers) S().present = false;
    return S().present;
}

void SpaceChanged(int64_t bytes)
{
    if (S().freeBytes < 0) return;
    S().freeBytes -= bytes;
    if (S().freeBytes < 0) S().freeBytes = 0;
}

Error Room(uint64_t bytes, bool margin)
{
    if (S().freeBytes < 0) return Error::None;
    const uint64_t need = bytes + (margin ? 1024 * 1024 : 0);
    return static_cast<uint64_t>(S().freeBytes) >= need ? Error::None : Error::Full;
}

uint32_t NowMs()
{
    if (S().fakeClock) return S().nowMs;
    using namespace std::chrono;
    return static_cast<uint32_t>(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

void* AllocateIoBlock(std::size_t bytes)
{
    void* block = std::malloc(bytes);
    if (block != nullptr) ++S().ioBlocks;
    return block;
}

void FreeIoBlock(void* block)
{
    if (block == nullptr) return;
    --S().ioBlocks;
    std::free(block);
}

std::string AppFolder()
{
    if (!S().appFolder.empty()) return S().appFolder;
    return S().root.empty() ? std::string("Apps/HostApp") : S().root + "/Apps/HostApp";
}

void Warn(const char* line)
{
    S().warnings.emplace_back(line);
}

}  // namespace CardenzaHAL::Storage::detail

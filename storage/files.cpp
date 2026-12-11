// storage/files.h: files on the card through POSIX calls (detail::Ops), the card's state through storage/internal/card.h.

#include "storage/files.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <initializer_list>
#include <mutex>
#include <unistd.h>

#include "storage/internal/card.h"
#include "storage/internal/files_internal.h"

namespace CardenzaHAL::Storage {

const char* Describe(Error error)
{
    switch (error)
    {
    case Error::None: return "OK";
    case Error::NoCard: return "NO SD CARD";
    case Error::CardLost: return "SD CARD LOST";
    case Error::Lent: return "CARD ON COMPUTER";
    case Error::NotFound: return "NOT FOUND";
    case Error::Exists: return "NAME TAKEN";
    case Error::NotEmpty: return "FOLDER NOT EMPTY";
    case Error::Full: return "CARD FULL";
    case Error::TooLarge: return "TOO LARGE";
    case Error::BadName: return "BAD NAME";
    case Error::BadData: return "DAMAGED FILE";
    case Error::Io: return "CARD ERROR";
    case Error::Busy: return "FILE IN USE";
    case Error::NoMemory: return "NO MEMORY";
    }
    return "CARD ERROR";
}

}  // namespace CardenzaHAL::Storage

namespace CardenzaHAL::Storage::Files {

namespace {

using detail::Ops;

constexpr std::size_t kWriterBlockBytes = 4096;
constexpr std::size_t kMaxClaims = 12;
constexpr int kMaxLostNames = 9;
constexpr std::size_t kMaxNameLength = 64;

std::atomic<uint8_t> g_lastFailure{static_cast<uint8_t>(Error::None)};

char Lower(char c)
{
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

bool EqualNoCase(std::string_view a, std::string_view b)
{
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i)
        if (Lower(a[i]) != Lower(b[i])) return false;
    return true;
}

bool EndsWithNoCase(std::string_view text, std::string_view suffix)
{
    return text.size() >= suffix.size() && EqualNoCase(text.substr(text.size() - suffix.size()), suffix);
}

// <name>.lost1 ... <name>.lost9: a stale name kept because it may share a file's clusters (files.h).
bool IsLostSuffix(std::string_view name)
{
    return name.size() > 6 && name.back() >= '1' && name.back() <= '9' && EndsWithNoCase(name.substr(0, name.size() - 1), ".lost");
}

// The suffixes the library owns: a name a firmware may not write or remove through it.
bool IsReservedName(std::string_view name)
{
    return EndsWithNoCase(name, ".tmp") || EndsWithNoCase(name, ".bak") || IsLostSuffix(name);
}

// What List hides by default: the reserved suffixes and names starting with '.' (library internals).
bool IsInternalName(std::string_view name)
{
    return (!name.empty() && name.front() == '.') || IsReservedName(name);
}

std::string NameOf(const std::string& path)
{
    const std::size_t slash = path.find_last_of('/');
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

std::string ParentOf(const std::string& path)
{
    const std::size_t slash = path.find_last_of('/');
    if (slash == std::string::npos) return {};
    return slash == 0 ? std::string("/") : path.substr(0, slash);
}

bool OnCard(const std::string& path)
{
    const std::string root = detail::CardRoot();
    return !root.empty() && path.compare(0, root.size(), root) == 0 && (path.size() == root.size() || path[root.size()] == '/');
}

// Whether `path` may be used now: a path on the card needs a card that is mounted and not lent.
Error Access(const std::string& path)
{
    if (path.empty() || path.back() == '/') return Error::BadName;
    return OnCard(path) ? detail::CardAccess() : Error::None;
}

// After an operation on `path` failed: an I/O failure asks the card whether it still answers.
Error Failed(const std::string& path, Error error)
{
    if (error == Error::Io && OnCard(path) && !detail::CardAnswers()) error = Error::CardLost;
    if (error == Error::Io || error == Error::CardLost || error == Error::Full) g_lastFailure.store(static_cast<uint8_t>(error));
    return error;
}

enum class Doing { Open, Rename, Remove, MakeFolder, Read, Write };

// ESP-IDF's FAT says EACCES for a file open elsewhere (FR_LOCKED, with CONFIG_FATFS_FS_LOCK) and for a directory with
// no room left (FR_DENIED).
Error FromErrno(int code, Doing doing)
{
    switch (code)
    {
    case ENOENT:
    case ENOTDIR: return Error::NotFound;
    case EEXIST: return Error::Exists;
    case ENOSPC: return Error::Full;
    case ENOTEMPTY: return Error::NotEmpty;
    case EBUSY: return Error::Busy;
    case EACCES:
    case EPERM: return doing == Doing::MakeFolder ? Error::Full : Error::Busy;
    case EINVAL:
    case ENAMETOOLONG: return Error::BadName;
    case ENOMEM: return Error::NoMemory;
    default: return Error::Io;
    }
}

Error ErrnoFailure(const std::string& path, Doing doing)
{
    const int code = errno;
    return Failed(path, FromErrno(code, doing));
}

Kind KindOf(const std::string& path, struct stat* about = nullptr)
{
    struct stat info {};
    if (Ops().stat(path.c_str(), &info) != 0) return Kind::None;
    if (about != nullptr) *about = info;
    return S_ISDIR(info.st_mode) ? Kind::Folder : Kind::File;
}

bool IsFile(const std::string& path)
{
    return KindOf(path) == Kind::File;
}

// ---- One writer a file ------------------------------------------------------------------------------------------------

std::mutex g_claimMutex;
std::string g_claims[kMaxClaims];  // FAT ignores case: the paths in lower case; empty slots are free

std::string ClaimKey(const std::string& path)
{
    std::string key = path;
    for (char& c : key) c = Lower(c);
    return key;
}

bool Claim(const std::string& path)
{
    const std::string key = ClaimKey(path);
    std::lock_guard<std::mutex> lock(g_claimMutex);
    std::string* free = nullptr;
    for (std::string& claim : g_claims)
    {
        if (claim == key) return false;
        if (claim.empty() && free == nullptr) free = &claim;
    }
    if (free == nullptr) return false;
    *free = key;
    return true;
}

void Unclaim(const std::string& path)
{
    const std::string key = ClaimKey(path);
    std::lock_guard<std::mutex> lock(g_claimMutex);
    for (std::string& claim : g_claims)
        if (claim == key)
        {
            claim.clear();
            return;
        }
}

// Claims for the length of one call (a path, or two for a rename).
class Claims {
public:
    bool Take(const std::string& path)
    {
        if (count_ == 1 && ClaimKey(paths_[0]) == ClaimKey(path)) return true;  // a name changed only in case
        if (count_ >= 2 || !Claim(path)) return false;
        paths_[count_++] = path;
        return true;
    }
    ~Claims()
    {
        for (int i = 0; i < count_; ++i) Unclaim(paths_[i]);
    }

private:
    std::string paths_[2];
    int count_ = 0;
};

// ---- Names a cut rename may have left on one file -----------------------------------------------------------------------

// Whether `a` and `b` may be two names of one file's clusters. A rename cut by the power leaves the new directory entry a
// copy of the old one: the same size, the same time, the same first cluster. ESP-IDF's FAT gives no inode (0) and no
// cluster, so on the card the same size and time stand for it (a false alarm keeps a name it could have removed: never
// a loss); a computer's file systems give inodes (and its tests make such pairs as hard links). Empty files have no
// clusters to share.
//
// TODO(storage): the exact check on the board. Open both names through FatFs on the card's logical drive
// (ff_diskio_get_pdrv_card for the drive number, f_open("N:/Apps/..."), FA_READ) and compare FIL::obj.sclust: equal
// first clusters are the cut rename, anything else is two files that happen to match. It needs ff.h, which the web
// build's FAT (web/) does not provide yet, so it waits for a web/ that does (or a card_esp.cpp hook the web target
// stubs). Until then the size-and-time rule above decides, keeping names that could have gone.
bool MayShare(const std::string& a, const std::string& b)
{
    struct stat x {};
    struct stat y {};
    if (Ops().stat(a.c_str(), &x) != 0 || Ops().stat(b.c_str(), &y) != 0) return false;
    if (!S_ISREG(x.st_mode) || !S_ISREG(y.st_mode)) return false;
    if (x.st_ino != 0 && y.st_ino != 0) return x.st_dev == y.st_dev && x.st_ino == y.st_ino;
    return x.st_size > 0 && x.st_size == y.st_size && x.st_mtime == y.st_mtime;
}

std::string LostName(const std::string& base, int number)
{
    return base + ".lost" + static_cast<char>('0' + number);
}

// Renames `victim` (it may share clusters with `with`) to the first free <base>.lostN, which the library never removes.
Error Quarantine(const std::string& victim, const std::string& base, const std::string& with)
{
    for (int number = 1; number <= kMaxLostNames; ++number)
    {
        const std::string name = LostName(base, number);
        if (KindOf(name) != Kind::None) continue;
        if (Ops().rename(victim.c_str(), name.c_str()) != 0) return ErrnoFailure(victim, Doing::Rename);
        const std::string line = victim + " may be the same clusters as " + with +
                                 " (a rename cut by the power): kept as " + NameOf(name) +
                                 ", not removed; check the card on a computer (chkdsk, First Aid, fsck)";
        detail::Warn(line.c_str());
        return Error::None;
    }
    const std::string line = victim + " may be the same clusters as " + with + " and " + base + ".lost1-9 are taken: left as it is";
    detail::Warn(line.c_str());
    return Error::Exists;
}

// Removes `victim`, a stale name of the family `base` (<base>, its .tmp or .bak), unless it may share clusters with one of
// `others` or with a kept <base>.lostN: then it is kept as the next <base>.lostN instead. `sharedWith` (when given) is the
// name it may share with, or empty. Only for names that are there after an interrupted write: the normal path never
// gets here, so the .lostN look-ups cost nothing then.
Error RemoveStale(const std::string& victim, const std::string& base, std::initializer_list<std::string> others,
                  std::string* sharedWith = nullptr)
{
    if (sharedWith != nullptr) sharedWith->clear();
    if (KindOf(victim) == Kind::None) return Error::None;
    std::vector<std::string> candidates(others);
    for (int number = 1; number <= kMaxLostNames; ++number)
    {
        const std::string name = LostName(base, number);
        if (KindOf(name) != Kind::None) candidates.push_back(name);
    }
    for (const std::string& other : candidates)
    {
        if (ClaimKey(other) == ClaimKey(victim) || !MayShare(victim, other)) continue;
        if (sharedWith != nullptr) *sharedWith = other;
        return Quarantine(victim, base, other);
    }
    if (Ops().unlink(victim.c_str()) != 0 && errno != ENOENT) return ErrnoFailure(victim, Doing::Remove);
    return Error::None;
}

// ---- Reading and writing whole buffers ----------------------------------------------------------------------------------

// Writes all of it (retrying a short write); 0 or the errno.
int WriteAll(int fd, const void* data, std::size_t size)
{
    const auto* from = static_cast<const char*>(data);
    while (size > 0)
    {
        const ssize_t n = Ops().write(fd, from, size);
        if (n < 0)
        {
            if (errno == EINTR) continue;
            return errno;
        }
        if (n == 0) return ENOSPC;
        from += n;
        size -= static_cast<std::size_t>(n);
    }
    return 0;
}

int WriteAllAt(int fd, const void* data, std::size_t size, uint64_t offset)
{
    const auto* from = static_cast<const char*>(data);
    while (size > 0)
    {
        const ssize_t n = Ops().pwrite(fd, from, size, static_cast<off_t>(offset));
        if (n < 0)
        {
            if (errno == EINTR) continue;
            return errno;
        }
        if (n == 0) return ENOSPC;
        from += n;
        size -= static_cast<std::size_t>(n);
        offset += static_cast<uint64_t>(n);
    }
    return 0;
}

// The file <path>, else <path>.bak; empty when neither is there.
std::string ReadableOf(const std::string& path)
{
    if (IsFile(path)) return path;
    const std::string backup = path + ".bak";
    return IsFile(backup) ? backup : std::string();
}

// Opens what ReadAtomic reads, with its size.
Error OpenReadable(const std::string& path, int& fd, uint64_t& size)
{
    fd = -1;
    Error error = Access(path);
    if (error != Error::None) return error;
    const std::string source = ReadableOf(path);
    if (source.empty()) return Error::NotFound;
    fd = Ops().open(source.c_str(), O_RDONLY, 0);
    if (fd < 0) return ErrnoFailure(source, Doing::Open);
    struct stat info {};
    if (Ops().fstat(fd, &info) != 0 || !S_ISREG(info.st_mode) || info.st_size < 0)
    {
        Ops().close(fd);
        fd = -1;
        return Failed(source, Error::Io);
    }
    size = static_cast<uint64_t>(info.st_size);
    return Error::None;
}

// Reads exactly `size` bytes and then the end of the file: Io when there is more or less.
Error ReadExactly(int fd, const std::string& path, char* into, std::size_t size)
{
    std::size_t got = 0;
    while (got < size)
    {
        const ssize_t n = Ops().read(fd, into + got, size - got);
        if (n < 0)
        {
            if (errno == EINTR) continue;
            return ErrnoFailure(path, Doing::Read);
        }
        if (n == 0) return Failed(path, Error::Io);  // shorter than it said: it changed meanwhile
        got += static_cast<std::size_t>(n);
    }
    char extra = 0;
    ssize_t n = 0;
    do n = Ops().read(fd, &extra, 1);
    while (n < 0 && errno == EINTR);
    if (n != 0) return Failed(path, Error::Io);  // longer than it said
    return Error::None;
}

}  // namespace

}  // namespace CardenzaHAL::Storage::Files

namespace CardenzaHAL::Storage::detail {

Error PathAccess(const std::string& path)
{
    return Files::Access(path);
}

Error PathFailed(const std::string& path, int errnoValue)
{
    return Files::Failed(path, Files::FromErrno(errnoValue, Files::Doing::Write));
}

}  // namespace CardenzaHAL::Storage::detail

namespace CardenzaHAL::Storage::Files {

// ---- Names and paths ------------------------------------------------------------------------------------------------

bool IsValidName(std::string_view name)
{
    if (name.empty() || name.size() > kMaxNameLength) return false;
    if (name.front() == ' ' || name.front() == '.' || name.back() == ' ' || name.back() == '.') return false;
    for (const char c : name)
    {
        if (c < 32 || c > 126) return false;
        if (std::strchr("\\/:*?\"<>|", c) != nullptr) return false;
    }
    if (IsReservedName(name)) return false;
    // Windows' device names, alone or before an extension (CON, con.txt, COM1.log ...).
    const std::string_view stem = name.substr(0, name.find('.'));
    for (const char* reserved : {"CON", "PRN", "AUX", "NUL"})
        if (EqualNoCase(stem, reserved)) return false;
    if (stem.size() == 4 && (EqualNoCase(stem.substr(0, 3), "COM") || EqualNoCase(stem.substr(0, 3), "LPT")) && stem[3] >= '1' &&
        stem[3] <= '9')
        return false;
    return true;
}

std::string Join(std::string_view folder, std::string_view name)
{
    while (!name.empty() && name.front() == '/') name.remove_prefix(1);
    std::string path(folder);
    if (name.empty()) return path;
    if (path.empty()) return std::string(name);
    if (path.back() != '/') path.push_back('/');
    path.append(name);
    return path;
}

std::string Resolve(std::string_view path)
{
    std::string full = (!path.empty() && path.front() == '/') ? std::string(path) : Join(detail::AppFolder(), path);
    while (full.size() > 1 && full.back() == '/') full.pop_back();
    return full;
}

// ---- Looking ----------------------------------------------------------------------------------------------------------

Kind Stat(std::string_view path, uint64_t* size)
{
    if (size != nullptr) *size = 0;
    const std::string full = Resolve(path);
    if (Access(full) != Error::None) return Kind::None;
    struct stat info {};
    const Kind kind = KindOf(full, &info);
    if (kind == Kind::File && size != nullptr) *size = static_cast<uint64_t>(info.st_size);
    return kind;
}

Error List(std::string_view folder, std::vector<Entry>& out, const ListOptions& options, std::size_t* total)
{
    out.clear();
    if (total != nullptr) *total = 0;
    const std::string full = Resolve(folder);
    Error error = Access(full);
    if (error != Error::None) return error;
    DIR* directory = opendir(full.c_str());
    if (directory == nullptr) return errno == ENOENT || errno == ENOTDIR ? Error::NotFound : ErrnoFailure(full, Doing::Read);
    const auto before = [](const Entry& a, const Entry& b) {
        const std::size_t length = std::min(a.name.size(), b.name.size());
        for (std::size_t i = 0; i < length; ++i)
            if (Lower(a.name[i]) != Lower(b.name[i])) return Lower(a.name[i]) < Lower(b.name[i]);
        if (a.name.size() != b.name.size()) return a.name.size() < b.name.size();
        return a.name < b.name;
    };
    std::size_t count = 0;
    while (const dirent* item = readdir(directory))
    {
        std::string name = item->d_name;
        if (name.empty() || name == "." || name == "..") continue;
        const std::string path = Join(full, name);
        bool folderEntry = false;
#ifdef DT_DIR
        if (item->d_type == DT_DIR) folderEntry = true;
        else if (item->d_type == DT_UNKNOWN) folderEntry = KindOf(path) == Kind::Folder;
#else
        folderEntry = KindOf(path) == Kind::Folder;
#endif
        Entry entry;
        if (IsInternalName(name) && !options.internal)
        {
            // A file whose replacement was cut between its two renames is only <f>.bak: that is the file.
            if (!EndsWithNoCase(name, ".bak") || name.size() <= 4) continue;
            const std::string base = name.substr(0, name.size() - 4);
            if (base.empty() || KindOf(Join(full, base)) != Kind::None) continue;
            name = base;
        }
        entry.name = name;
        entry.folder = folderEntry;
        entry.unreadableName = name.find('?') != std::string::npos;
        ++count;
        if (options.limit == 0) continue;
        if (out.size() >= options.limit && !before(entry, out.back())) continue;
        if (options.sizes && !folderEntry)
        {
            struct stat info {};
            if (KindOf(path, &info) == Kind::File) entry.size = static_cast<uint64_t>(info.st_size);
        }
        out.insert(std::upper_bound(out.begin(), out.end(), entry, before), std::move(entry));
        if (out.size() > options.limit) out.pop_back();
    }
    closedir(directory);
    if (total != nullptr) *total = count;
    return Error::None;
}

namespace {

bool HoldsFileAt(const std::string& full, int depth)
{
    DIR* directory = opendir(full.c_str());
    if (directory == nullptr) return false;
    bool found = false;
    std::vector<std::string> folders;
    while (const dirent* item = found ? nullptr : readdir(directory))
    {
        const std::string name = item->d_name;
        if (name.empty() || name == "." || name == "..") continue;
        const std::string child = Join(full, name);
        if (KindOf(child) != Kind::Folder) found = true;
        else if (depth > 0) folders.push_back(child);
    }
    // The folders below once this one is closed: one open at a time.
    closedir(directory);
    for (const std::string& child : folders)
        if (!found) found = HoldsFileAt(child, depth - 1);
    return found;
}

}  // namespace

bool HoldsFile(std::string_view folder, int depth)
{
    const std::string full = Resolve(folder);
    return Access(full) == Error::None && HoldsFileAt(full, depth);
}

// ---- Folders and names ------------------------------------------------------------------------------------------------

Error MakeFolders(std::string_view path)
{
    const std::string full = Resolve(path);
    Error error = Access(full);
    if (error != Error::None) return error;
    std::size_t position = 0;
    if (OnCard(full))
    {
        // The mount point is not a folder FAT can make.
        position = detail::CardRoot().size();
        if (position == full.size()) return Error::None;
    }
    if (KindOf(full) == Kind::Folder) return Error::None;
    while (position < full.size())
    {
        std::size_t next = full.find('/', position + 1);
        if (next == std::string::npos) next = full.size();
        const std::string prefix = full.substr(0, next);
        position = next;
        if (prefix.empty() || prefix == "/") continue;
        const Kind kind = KindOf(prefix);
        if (kind == Kind::Folder) continue;
        if (kind == Kind::File) return Error::Exists;  // a file where a folder goes
        if (Ops().mkdir(prefix.c_str()) != 0 && KindOf(prefix) != Kind::Folder) return ErrnoFailure(prefix, Doing::MakeFolder);
    }
    return Error::None;
}

Error RemoveFile(std::string_view path)
{
    const std::string full = Resolve(path);
    if (IsReservedName(NameOf(full))) return Error::BadName;
    Error error = Access(full);
    if (error != Error::None) return error;
    Claims claims;
    if (!claims.Take(full)) return Error::Busy;
    struct stat info {};
    const Kind kind = KindOf(full, &info);
    if (kind == Kind::Folder) return Error::BadName;
    const std::string backup = full + ".bak";
    const std::string temporary = full + ".tmp";
    const bool hasBackup = IsFile(backup);
    const bool hasTemporary = IsFile(temporary);
    if (!hasBackup && !hasTemporary)
    {
        if (kind == Kind::None) return Error::None;
        if (Ops().unlink(full.c_str()) != 0 && errno != ENOENT) return ErrnoFailure(full, Doing::Remove);
        detail::SpaceChanged(-static_cast<int64_t>(info.st_size));
        return Error::None;
    }
    // What an interrupted write left: each name goes, unless it may share its clusters with another that stays.
    error = RemoveStale(temporary, full, {backup, full});
    if (error == Error::None) error = RemoveStale(backup, full, {full});
    if (error == Error::None) error = RemoveStale(full, full, {});
    detail::SpaceChanged(-static_cast<int64_t>(info.st_size));
    return error;
}

Error RemoveEmptyFolder(std::string_view path)
{
    const std::string full = Resolve(path);
    Error error = Access(full);
    if (error != Error::None) return error;
    const Kind kind = KindOf(full);
    if (kind == Kind::None) return Error::NotFound;
    if (kind == Kind::File) return Error::BadName;
    if (Ops().rmdir(full.c_str()) == 0) return Error::None;
    const int code = errno;
    if (code == ENOTEMPTY || code == EEXIST || HoldsFile(full, 0)) return Error::NotEmpty;
    // FAT says EACCES (FR_DENIED) for a folder with an empty folder in it.
    if (DIR* directory = opendir(full.c_str()))
    {
        bool empty = true;
        while (const dirent* item = readdir(directory))
            if (std::strcmp(item->d_name, ".") != 0 && std::strcmp(item->d_name, "..") != 0) empty = false;
        closedir(directory);
        if (!empty) return Error::NotEmpty;
    }
    errno = code;
    return ErrnoFailure(full, Doing::Remove);
}

Error Rename(std::string_view from, std::string_view to)
{
    const std::string source = Resolve(from);
    const std::string target = Resolve(to);
    if (IsReservedName(NameOf(source)) || IsReservedName(NameOf(target))) return Error::BadName;
    Error error = Access(source);
    if (error == Error::None) error = Access(target);
    if (error != Error::None) return error;
    if (source == target) return KindOf(source) == Kind::None ? Error::NotFound : Error::None;
    Claims claims;
    if (!claims.Take(source) || !claims.Take(target)) return Error::Busy;
    struct stat sourceInfo {};
    const Kind kind = KindOf(source, &sourceInfo);
    if (kind == Kind::None) return Error::NotFound;
    // FAT ignores case: "song.txt" to "Song.txt" finds the file itself under the new name.
    bool caseOnly = false;
    struct stat targetInfo {};
    if (KindOf(target, &targetInfo) != Kind::None)
    {
        const bool sameFile = EqualNoCase(source, target) &&
                              (sourceInfo.st_ino == 0 || (sourceInfo.st_ino == targetInfo.st_ino && sourceInfo.st_dev == targetInfo.st_dev));
        if (!sameFile) return Error::Exists;
        caseOnly = true;
    }
    if (KindOf(ParentOf(target)) != Kind::Folder) return Error::NotFound;
    if (kind == Kind::File)
    {
        // What an interrupted write left beside the file stays with its old name, where it would bring the old version
        // back (ReadAtomic, List): it goes first.
        std::string sharedWith;
        error = RemoveStale(source + ".tmp", source, {source, source + ".bak"}, &sharedWith);
        if (error == Error::None && sharedWith.empty()) error = RemoveStale(source + ".bak", source, {source}, &sharedWith);
        if (error != Error::None) return error;
        // The file may be the same clusters as a name kept beside it: it stays where the log said, for the disk check.
        if (ClaimKey(sharedWith) == ClaimKey(source)) return Error::BadData;
    }
    if (!caseOnly)
    {
        if (Ops().rename(source.c_str(), target.c_str()) != 0) return ErrnoFailure(source, Doing::Rename);
        return Error::None;
    }
    // By way of <to>.bak: a cut in between leaves the file where ReadAtomic and List take it for <to>.
    const std::string middle = target + ".bak";
    if (KindOf(middle) != Kind::None) return Error::Exists;
    if (Ops().rename(source.c_str(), middle.c_str()) != 0) return ErrnoFailure(source, Doing::Rename);
    if (Ops().rename(middle.c_str(), target.c_str()) != 0)
    {
        error = ErrnoFailure(middle, Doing::Rename);
        Ops().rename(middle.c_str(), source.c_str());
        return error;
    }
    return Error::None;
}

// ---- Replacing a file whole -------------------------------------------------------------------------------------------

Error AtomicWriter::Fail(Error error)
{
    if (error_ == Error::None) error_ = error;
    return error_;
}

void AtomicWriter::Close(bool removeTemporary)
{
    if (fd_ >= 0)
    {
        Ops().close(fd_);
        fd_ = -1;
    }
    if (removeTemporary && !path_.empty())
        Ops().unlink((path_ + ".tmp").c_str());  // ours, made by Begin: no other name can share it
    if (block_ != nullptr)
    {
        detail::FreeIoBlock(block_);
        block_ = nullptr;
    }
    used_ = 0;
    if (claimed_)
    {
        Unclaim(path_);
        claimed_ = false;
    }
}

void AtomicWriter::Abort()
{
    if (fd_ >= 0 || claimed_) Close(fd_ >= 0);
    path_.clear();
    error_ = Error::None;
    written_ = size_ = 0;
    previousShared_ = backupShared_ = false;
}

Error AtomicWriter::Begin(std::string_view path, const WriteOptions& options)
{
    return Begin(path, options, 0);
}

Error AtomicWriter::Begin(std::string_view path, const WriteOptions& options, uint64_t size)
{
    Abort();
    if (path.empty()) return Error::BadName;
    const std::string full = Resolve(path);
    const std::string name = NameOf(full);
    if (name.empty() || IsReservedName(name)) return Error::BadName;
    Error error = Access(full);
    if (error != Error::None) return error;
    if (KindOf(full) == Kind::Folder) return Error::BadName;
    if (!Claim(full)) return Error::Busy;
    path_ = full;
    options_ = options;
    claimed_ = true;
    const auto refuse = [this](Error why) {
        Close(false);
        path_.clear();
        return why;
    };
    if (options.reserveBytes > 0 && (error = detail::Room(options.reserveBytes, true)) != Error::None) return refuse(error);
    if (size > 0 && (error = detail::Room(size, false)) != Error::None) return refuse(error);
    if (KindOf(ParentOf(full)) != Kind::Folder) return refuse(Error::NotFound);
    const std::string temporary = full + ".tmp";
    constexpr int kCreate = O_WRONLY | O_CREAT | O_EXCL | O_TRUNC;
    int fd = Ops().open(temporary.c_str(), kCreate, 0644);
    if (fd < 0 && errno == EEXIST)
    {
        // A write the power cut left behind: its .tmp goes (or is kept, when a cut rename left it one of the file's names).
        std::string sharedWith;
        error = RemoveStale(temporary, full, {full, full + ".bak"}, &sharedWith);
        if (error != Error::None) return refuse(error);
        if (ClaimKey(sharedWith) == ClaimKey(full)) previousShared_ = true;
        else if (!sharedWith.empty()) backupShared_ = true;
        fd = Ops().open(temporary.c_str(), kCreate, 0644);
    }
    if (fd < 0) return refuse(ErrnoFailure(temporary, Doing::Open));
    fd_ = fd;
    return Error::None;
}

Error AtomicWriter::Flush()
{
    if (used_ == 0) return Error::None;
    const int code = WriteAll(fd_, block_, used_);
    if (code != 0)
    {
        errno = code;
        return Fail(ErrnoFailure(path_ + ".tmp", Doing::Write));
    }
    written_ += used_;
    used_ = 0;
    return Error::None;
}

Error AtomicWriter::Write(const void* data, std::size_t size)
{
    if (fd_ < 0) return error_ != Error::None ? error_ : Error::BadData;
    if (error_ != Error::None) return error_;
    if (size == 0) return Error::None;
    const auto* from = static_cast<const char*>(data);
    if (block_ == nullptr && size < kWriterBlockBytes) block_ = static_cast<char*>(detail::AllocateIoBlock(kWriterBlockBytes));
    if (block_ != nullptr && size <= kWriterBlockBytes - used_)
    {
        std::memcpy(block_ + used_, from, size);
        used_ += size;
        size_ += size;
        return used_ == kWriterBlockBytes ? Flush() : Error::None;
    }
    Error error = Flush();
    if (error != Error::None) return error;
    if (block_ != nullptr && size < kWriterBlockBytes)
    {
        std::memcpy(block_, from, size);
        used_ = size;
        size_ += size;
        return Error::None;
    }
    // Large (or no block): straight from the caller's memory.
    const int code = WriteAll(fd_, from, size);
    if (code != 0)
    {
        errno = code;
        return Fail(ErrnoFailure(path_ + ".tmp", Doing::Write));
    }
    written_ += size;
    size_ += size;
    return Error::None;
}

Error AtomicWriter::WriteAt(uint64_t offset, const void* data, std::size_t size)
{
    if (fd_ < 0) return error_ != Error::None ? error_ : Error::BadData;
    if (error_ != Error::None) return error_;
    if (offset > size_) return Error::BadData;  // no holes
    const auto* from = static_cast<const char*>(data);
    const std::size_t inside = static_cast<std::size_t>(std::min<uint64_t>(size, size_ - offset));
    if (inside > 0)
    {
        Error error = Flush();
        if (error != Error::None) return error;
        // Over what is written (a header at the end): positioned, so the appends go on where they were.
        const int code = WriteAllAt(fd_, from, inside, offset);
        if (code != 0)
        {
            errno = code;
            return Fail(ErrnoFailure(path_ + ".tmp", Doing::Write));
        }
    }
    return size > inside ? Write(from + inside, size - inside) : Error::None;
}

Error AtomicWriter::Commit()
{
    if (fd_ < 0) return error_ != Error::None ? error_ : Error::BadData;
    Error error = error_ != Error::None ? error_ : Flush();
    const std::string temporary = path_ + ".tmp";
    if (error == Error::None && Ops().fsync(fd_) != 0) error = ErrnoFailure(temporary, Doing::Write);
    const int fd = fd_;
    fd_ = -1;
    if (Ops().close(fd) != 0 && error == Error::None) error = ErrnoFailure(temporary, Doing::Write);
    if (error != Error::None)
    {
        Close(true);
        error_ = error;
        return error;
    }
    // FAT cannot rename over a file: the old one becomes the backup until the new one is in place, so an interruption
    // leaves the old file, the backup or the new file.
    const std::string backup = path_ + ".bak";
    struct stat oldInfo {};
    const bool existing = KindOf(path_, &oldInfo) == Kind::File;
    if (existing)
    {
        if (IsFile(backup))
        {
            std::string sharedWith;
            error = RemoveStale(backup, path_, {path_}, &sharedWith);
            if (ClaimKey(sharedWith) == ClaimKey(path_)) previousShared_ = true;
        }
        if (error == Error::None && Ops().rename(path_.c_str(), backup.c_str()) != 0) error = ErrnoFailure(path_, Doing::Rename);
    }
    if (error == Error::None && Ops().rename(temporary.c_str(), path_.c_str()) != 0)
    {
        error = ErrnoFailure(temporary, Doing::Rename);
        if (existing) Ops().rename(backup.c_str(), path_.c_str());
    }
    if (error != Error::None)
    {
        Close(true);
        error_ = error;
        return error;
    }
    // The new file is in place. The backup goes: the file it was, or a backup an earlier interruption left.
    if (!options_.keepPrevious && IsFile(backup))
    {
        const bool shared = existing ? previousShared_ : backupShared_;
        if (shared) (void)Quarantine(backup, path_, existing ? "a name kept before" : path_ + ".tmp");
        else if (existing) Ops().unlink(backup.c_str());  // failing, it is a stale backup the next write removes
        else (void)RemoveStale(backup, path_, {path_});
    }
    detail::SpaceChanged(static_cast<int64_t>(size_) - (existing && options_.keepPrevious ? 0 : static_cast<int64_t>(oldInfo.st_size)));
    Close(false);
    path_.clear();
    return Error::None;
}

Error WriteAtomic(std::string_view path, const void* data, std::size_t size, const WriteOptions& options)
{
    AtomicWriter writer;
    const Error error = writer.Begin(path, options, size);
    if (error != Error::None) return error;
    // Straight from the caller's memory: no block.
    const int code = size > 0 ? WriteAll(writer.fd_, data, size) : 0;
    if (code != 0)
    {
        errno = code;
        writer.Fail(ErrnoFailure(writer.path_ + ".tmp", Doing::Write));
    }
    else
    {
        writer.written_ = writer.size_ = size;
    }
    return writer.Commit();
}

Error WriteAtomic(std::string_view path, std::string_view text, const WriteOptions& options)
{
    return WriteAtomic(path, text.data(), text.size(), options);
}

Error ReadAtomic(std::string_view path, std::string& out, std::size_t maxBytes)
{
    const std::string full = Resolve(path);
    int fd = -1;
    uint64_t size = 0;
    Error error = OpenReadable(full, fd, size);
    if (error != Error::None) return error;
    if (size > maxBytes)
    {
        Ops().close(fd);
        return Error::TooLarge;
    }
    std::string text;
    text.resize(static_cast<std::size_t>(size));
    error = ReadExactly(fd, full, text.empty() ? nullptr : &text[0], text.size());
    Ops().close(fd);
    if (error == Error::None) out = std::move(text);
    return error;
}

Error ReadAtomic(std::string_view path, void* buffer, std::size_t capacity, std::size_t* size)
{
    if (size != nullptr) *size = 0;
    const std::string full = Resolve(path);
    int fd = -1;
    uint64_t length = 0;
    Error error = OpenReadable(full, fd, length);
    if (error != Error::None) return error;
    if (length > capacity)
    {
        Ops().close(fd);
        return Error::TooLarge;
    }
    error = ReadExactly(fd, full, static_cast<char*>(buffer), static_cast<std::size_t>(length));
    Ops().close(fd);
    if (error == Error::None && size != nullptr) *size = static_cast<std::size_t>(length);
    return error;
}

int OpenForReading(std::string_view path, Error* error)
{
    int fd = -1;
    uint64_t size = 0;
    const Error result = OpenReadable(Resolve(path), fd, size);
    if (error != nullptr) *error = result;
    return fd;
}

// ---- Appending --------------------------------------------------------------------------------------------------------

Error Appender::Fail(Error error)
{
    if (error_ == Error::None) error_ = error;
    return error_;
}

Error Appender::Open(std::string_view path, uint32_t syncEveryMs, std::size_t blockBytes)
{
    (void)Close();
    error_ = Error::None;
    if (path.empty()) return Error::BadName;
    const std::string full = Resolve(path);
    if (NameOf(full).empty() || IsReservedName(NameOf(full))) return Error::BadName;
    Error error = Access(full);
    if (error != Error::None) return error;
    if (!Claim(full)) return Error::Busy;
    const int fd = Ops().open(full.c_str(), O_WRONLY | O_CREAT | O_APPEND, 0644);
    struct stat info {};
    if (fd < 0 || Ops().fstat(fd, &info) != 0)
    {
        error = fd < 0 ? ErrnoFailure(full, Doing::Open) : Failed(full, Error::Io);
        if (fd >= 0) Ops().close(fd);
        Unclaim(full);
        return error;
    }
    path_ = full;
    fd_ = fd;
    claimed_ = true;
    size_ = static_cast<uint64_t>(info.st_size);
    capacity_ = std::max<std::size_t>(blockBytes, 512);
    syncEveryMs_ = syncEveryMs;
    syncedAt_ = detail::NowMs();
    unsynced_ = false;
    return Error::None;
}

Error Appender::Flush()
{
    if (used_ == 0) return Error::None;
    const int code = WriteAll(fd_, block_, used_);
    used_ = 0;  // on a full card what went is kept and the rest is dropped: the file ends at the last whole write
    if (code != 0)
    {
        errno = code;
        return Fail(ErrnoFailure(path_, Doing::Write));
    }
    return Error::None;
}

Error Appender::Append(const void* data, std::size_t size)
{
    if (fd_ < 0) return error_ != Error::None ? error_ : Error::BadData;
    if (error_ != Error::None) return error_;
    const auto* from = static_cast<const char*>(data);
    if (block_ == nullptr && size > 0) block_ = static_cast<char*>(detail::AllocateIoBlock(capacity_));
    std::size_t left = size;
    while (left > 0)
    {
        if (block_ == nullptr || (used_ == 0 && left >= capacity_))
        {
            // No block, or whole blocks: straight from the caller's memory.
            const std::size_t bytes = block_ == nullptr ? left : left / capacity_ * capacity_;
            const int code = WriteAll(fd_, from, bytes);
            if (code != 0)
            {
                errno = code;
                return Fail(ErrnoFailure(path_, Doing::Write));
            }
            from += bytes;
            left -= bytes;
            size_ += bytes;
            continue;
        }
        const std::size_t bytes = std::min(left, capacity_ - used_);
        std::memcpy(block_ + used_, from, bytes);
        used_ += bytes;
        from += bytes;
        left -= bytes;
        size_ += bytes;
        if (used_ == capacity_)
        {
            const Error error = Flush();
            if (error != Error::None) return error;
        }
    }
    if (size > 0)
    {
        unsynced_ = true;
        detail::SpaceChanged(static_cast<int64_t>(size));
    }
    if (unsynced_ && detail::NowMs() - syncedAt_ >= syncEveryMs_) return Sync();
    return Error::None;
}

Error Appender::Sync()
{
    if (fd_ < 0) return error_;
    Error error = Flush();
    if (error == Error::None && unsynced_)
    {
        if (Ops().fsync(fd_) != 0) error = Fail(ErrnoFailure(path_, Doing::Write));
        unsynced_ = false;
    }
    syncedAt_ = detail::NowMs();
    return error;
}

Error Appender::Close()
{
    if (fd_ < 0)
    {
        if (claimed_) Unclaim(path_);
        claimed_ = false;
        return Error::None;
    }
    Error error = Sync();
    if (Ops().close(fd_) != 0 && error == Error::None) error = Fail(ErrnoFailure(path_, Doing::Write));
    fd_ = -1;
    if (block_ != nullptr) detail::FreeIoBlock(block_);
    block_ = nullptr;
    used_ = 0;
    if (claimed_) Unclaim(path_);
    claimed_ = false;
    return error;
}

Error Rotate(std::string_view path, uint64_t maxBytes)
{
    const std::string full = Resolve(path);
    const std::string name = NameOf(full);
    if (name.empty() || IsReservedName(name)) return Error::BadName;
    Error error = Access(full);
    if (error != Error::None) return error;
    struct stat info {};
    if (KindOf(full, &info) != Kind::File || static_cast<uint64_t>(info.st_size) <= maxBytes) return Error::None;
    const std::size_t dot = name.find_last_of('.');
    const std::string older = (dot == std::string::npos || dot == 0) ? full + ".1"
                                                                      : Join(ParentOf(full), name.substr(0, dot) + ".1" + name.substr(dot));
    Claims claims;
    if (!claims.Take(full) || !claims.Take(older)) return Error::Busy;
    // A rotation cut inside its rename leaves both names on the log's clusters: the older one is then kept, not removed.
    error = RemoveStale(older, full, {full});
    if (error != Error::None) return error;
    if (Ops().rename(full.c_str(), older.c_str()) != 0) return ErrnoFailure(full, Doing::Rename);
    return Error::None;
}

// ---- Holding a file ---------------------------------------------------------------------------------------------------

FileGuard::FileGuard(std::string_view path) : path_(Resolve(path))
{
    held_ = Claim(path_);
}

FileGuard::~FileGuard()
{
    if (held_) Unclaim(path_);
}

Error LastFailure()
{
    return static_cast<Error>(g_lastFailure.load());
}

}  // namespace CardenzaHAL::Storage::Files

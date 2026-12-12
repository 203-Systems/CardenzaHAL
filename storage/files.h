#pragma once

// Files on the SD card that survive the power going at any moment (docs/SD-CARD.md, "Rules for files"): replace a file
// whole (WriteAtomic, AtomicWriter) and read it back (ReadAtomic, OpenForReading), append to logs, recordings and
// data series (Appender, Rotate), list, make, rename and remove, each step checked and every failure an Error.
//
// - Paths: from "/" ("/sdcard/Apps/<AppName>/...", Storage::AppPath), or relative to this firmware's folder:
//   "Saves/slot.dat" is AppPath("Saves/slot.dat").
// - The card: every call refuses a path on the card while none is mounted (Error::NoCard) or while it is lent to a
//   computer (Error::Lent), and touches nothing then. After an operation the card failed, the call asks the card
//   whether it still answers (Storage::CheckAfterIoError: the firmware need not) and says CardLost when it does not.
// - One writer a file: while the library writes, renames or removes a file (or a FileGuard holds it), another of
//   these calls on the same name gets Error::Busy at once; nothing waits.
// - Plain POSIX (open, read, write, fsync, rename, unlink): the same source builds for a computer's tests and
//   simulators, where storage/card_host.h stands for the card.
// - Any task but the audio task or an interrupt. A small file (settings, a save) is fine on the UI's task; a big one is
//   work for a task below it (storage/io_queue.h).

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace CardenzaHAL::Storage {

    // What went wrong. Describe() gives a short ASCII text for the log and the screen.
    enum class Error : uint8_t {
        None,
        NoCard,     // no card mounted (or none at all)
        CardLost,   // the card stopped answering during the operation (it is retired: Storage::IsMounted() is false)
        Lent,       // the card is lent to a computer as a USB drive (Storage::LentToComputer)
        NotFound,   // no such file or folder (or its folder is missing)
        Exists,     // the new name is taken (nothing is ever replaced by a rename)
        NotEmpty,   // a folder that still holds something
        Full,       // the card is full (or would be: a write that asked for room it has not)
        TooLarge,   // more than the caller's limit
        BadName,    // a name the library refuses (a reserved suffix, a folder where a file was asked for, ...)
        BadData,    // what was read is damaged (a save slot whose checks fail)
        Io,         // the card refused the operation and still answers
        Busy,       // the file is being written, renamed or removed by another call, or is held by a FileGuard (or is
                    // open: FAT refuses to rename or remove an open file)
        NoMemory,   // no RAM for the operation
    };
    // "NO SD CARD", "CARD FULL", "FILE IN USE", ...: upper-case ASCII, at most 20 characters.
    const char* Describe(Error error);

}  // namespace CardenzaHAL::Storage

namespace CardenzaHAL::Storage::Files {

    // ---- Names and paths ----------------------------------------------------------------------------------------

    // The rules for a file or folder name a firmware makes (docs/SD-CARD.md "Names"): 1-64 characters of printable
    // ASCII without \ / : * ? " < > |, no space or '.' at either end (so no name starting with '.'), not a name
    // Windows reserves (CON, NUL, COM1, ... before the first '.'), and none of the library's own suffixes (.tmp, .bak,
    // .lost1 ... .lost9). Names a user made on a computer may break these rules and are still read; the library only
    // refuses its own suffixes in the files it writes.
    bool IsValidName(std::string_view name);
    // "a" + "/" + "b" without doubling the '/'; an empty part gives the other.
    std::string Join(std::string_view folder, std::string_view name);
    // The full path: `path` when it starts with '/', else Join(Storage::AppDir(), path).
    std::string Resolve(std::string_view path);

    // ---- Looking ---------------------------------------------------------------------------------------------------

    enum class Kind : uint8_t { None, File, Folder };
    // What is at `path` (None when nothing is, the card is not there, or the path is refused), and a file's size.
    Kind Stat(std::string_view path, uint64_t* size = nullptr);

    struct Entry {
        std::string name;              // as the card spells it
        bool folder = false;
        uint64_t size = 0;             // a file's size, with ListOptions::sizes (else 0)
        // The name has a '?': a character the card's code page cannot show (a name a user typed in Chinese on a
        // computer, say). Show it, but it cannot be opened by that name: ask the user to rename it on a computer.
        bool unreadableName = false;
    };
    struct ListOptions {
        std::size_t limit = 256;  // at most this many entries, the first ones in the order (no unbounded list)
        bool sizes = false;       // fill Entry::size: one stat per file (a folder of 1000 files takes a while)
        bool internal = false;    // also the library's own names (.tmp, .bak, .lostN, names that start with '.');
                                  // without it a file whose replacement was cut (only <f>.bak left) shows as <f>
    };
    // The entries of `folder` sorted by name without case (then with case), at most `options.limit`; `total` (when
    // given) is how many there were. NotFound when the folder is missing.
    Error List(std::string_view folder, std::vector<Entry>& out, const ListOptions& options = {}, std::size_t* total = nullptr);
    // Whether `folder` holds a file, or one of its folders does down to `depth` levels below it (one folder open at a
    // time). False when it is missing.
    bool HoldsFile(std::string_view folder, int depth = 0);

    // ---- Folders and names -----------------------------------------------------------------------------------------

    // mkdir -p: every missing folder of `path`, below the card's mount point (never the mount point itself).
    Error MakeFolders(std::string_view path);
    // Removes a file, and what the library left of it (<path>.bak, <path>.tmp), so a removed file does not come back
    // from its backup. A missing file is not an error; a folder is BadName (RemoveEmptyFolder).
    Error RemoveFile(std::string_view path);
    // Removes an empty folder: NotEmpty when it holds anything.
    Error RemoveEmptyFolder(std::string_view path);
    // One rename (a file or a folder with everything in it, within the card): never over an existing name (Exists).
    // A name that changes only in case ("song.txt" to "Song.txt": one name to FAT) goes by way of <to>.bak, which
    // ReadAtomic and List take for <to> should the power go in between. What an interrupted write left beside a file
    // (<from>.tmp, <from>.bak) is removed first, so it cannot bring an old version back under the old name; BadData
    // when the file may be the same clusters as such a name (it is then left where it is: files.h, below).
    Error Rename(std::string_view from, std::string_view to);

    // ---- Replacing a file whole ------------------------------------------------------------------------------------
    //
    // The scheme (CardenzaSynth's, byte for byte): the new contents go to <path>.tmp, which is flushed, synced and
    // closed; a stale <path>.bak is removed; <path> becomes <path>.bak; <path>.tmp becomes <path>; <path>.bak is
    // removed (kept with keepPrevious). The power going at any step leaves <path> or <path>.bak whole, and the readers
    // below take <path>, else <path>.bak, never <path>.tmp.
    //
    // A rename cut by the power can leave two names on one file's clusters (FAT writes the new name before it clears
    // the old one). Removing either name would free clusters the other still uses, which a later file then takes:
    // silent damage. So before the library removes a stale <path>.tmp or <path>.bak it checks that the stale name
    // does not share the file (same size and time on FAT; same inode on a computer); if it may, the stale name is
    // renamed to <path>.lost1 (.lost2, ...) instead, never removed by the library, and the log asks for a disk check
    // on a computer. This costs nothing unless a stale name is there.

    struct WriteOptions {
        bool keepPrevious = false;  // leave the previous version as <path>.bak (ReadAtomic reads it only without <path>)
        // The write needs this much room on the card (the whole file, for an AtomicWriter that does not know its size
        // up front): Full, before anything is written, when the card is known to have less than this plus a margin
        // (1 MB or 1% of the card, the larger). 0: only the data itself is checked against the known free space.
        uint64_t reserveBytes = 0;
    };

    // Writes `size` bytes from `data` (any RAM: from PSRAM the card's DMA goes a sector at a time) as the whole of
    // `path`. Its folder must exist (MakeFolders).
    Error WriteAtomic(std::string_view path, const void* data, std::size_t size, const WriteOptions& options = {});
    Error WriteAtomic(std::string_view path, std::string_view text, const WriteOptions& options = {});

    // The same for a file made in pieces (a recording, an export, a transcoded sample): Begin, Write (and WriteAt for
    // a header written again at the end) as often as needed, then Commit. Abort, or destroying it before Commit,
    // removes <path>.tmp and leaves <path> as it was. Small writes are gathered in a 4 KB block of internal RAM.
    class AtomicWriter {
    public:
        AtomicWriter() = default;
        ~AtomicWriter() { Abort(); }
        AtomicWriter(const AtomicWriter&) = delete;
        AtomicWriter& operator=(const AtomicWriter&) = delete;

        Error Begin(std::string_view path, const WriteOptions& options = {});
        Error Write(const void* data, std::size_t size);
        // At `offset` in the new file (up to its end so far: no holes).
        Error WriteAt(uint64_t offset, const void* data, std::size_t size);
        // Puts the new file in place. Its result is the writer's first failure, if any (then nothing changed).
        Error Commit();
        void Abort();
        bool IsOpen() const { return fd_ >= 0; }
        uint64_t Size() const { return size_; }

    private:
        friend Error WriteAtomic(std::string_view path, const void* data, std::size_t size, const WriteOptions& options);
        // Begin for `size` bytes known up front: refused (Full) before anything is written when they do not fit.
        Error Begin(std::string_view path, const WriteOptions& options, uint64_t size);
        Error Flush();
        Error Fail(Error error);
        void Close(bool removeTemporary);

        std::string path_;
        WriteOptions options_{};
        int fd_ = -1;
        char* block_ = nullptr;
        std::size_t used_ = 0;      // bytes in block_, which belong at offset written_
        uint64_t written_ = 0;      // bytes in the file
        uint64_t size_ = 0;         // the file's length, buffered bytes included
        Error error_ = Error::None;
        bool claimed_ = false;
        bool previousShared_ = false;  // the file being replaced may share its clusters with a stale name
        bool backupShared_ = false;    // the stale <path>.bak may share its clusters with a stale <path>.tmp
    };

    // Reads <path>, else <path>.bak (never <path>.tmp) into `out`: NotFound when neither is there, TooLarge when it is
    // over `maxBytes`, Io when it changed size while read.
    Error ReadAtomic(std::string_view path, std::string& out, std::size_t maxBytes);
    // The same into a buffer: `size` is what was read.
    Error ReadAtomic(std::string_view path, void* buffer, std::size_t capacity, std::size_t* size);
    // A descriptor of <path>, else <path>.bak, for reading in blocks (read(), pread(); never through an unbuffered
    // FILE, which reads a byte at a time); the caller close()s it. -1 when neither opens (`error` says why).
    int OpenForReading(std::string_view path, Error* error = nullptr);

    // ---- Appending -------------------------------------------------------------------------------------------------

    // Appends to a file (a log, a recording, a data logger's series), synced at least every `syncEveryMs` while it
    // is written: what was appended before the last sync survives the power going, what came after may be cut short
    // (readers tolerate a short last record: lines that end in '\n', or records with a length and a check). Writes
    // go out in blocks of `blockBytes` from internal RAM. A full card is Error::Full, and what was written stays.
    class Appender {
    public:
        Appender() = default;
        ~Appender() { Close(); }
        Appender(const Appender&) = delete;
        Appender& operator=(const Appender&) = delete;

        // Opens (or makes) `path`; its folder must exist.
        Error Open(std::string_view path, uint32_t syncEveryMs = 1000, std::size_t blockBytes = 2048);
        Error Append(const void* data, std::size_t size);
        Error Append(std::string_view text) { return Append(text.data(), text.size()); }
        // What was appended, on the card now.
        Error Sync();
        // Sync and close (its result is Sync's). Nothing happens when it is not open.
        Error Close();
        bool IsOpen() const { return fd_ >= 0; }
        uint64_t Size() const { return size_; }  // the file's size, what waits in the block included

    private:
        Error Flush();
        Error Fail(Error error);

        std::string path_;
        int fd_ = -1;
        char* block_ = nullptr;
        std::size_t capacity_ = 0;
        std::size_t used_ = 0;
        uint64_t size_ = 0;
        uint32_t syncEveryMs_ = 1000;
        uint32_t syncedAt_ = 0;
        bool unsynced_ = false;
        bool claimed_ = false;
        Error error_ = Error::None;
    };

    // When <path> is over `maxBytes`: it becomes <name>.1.<ext> (log.txt to log.1.txt; the one there before goes).
    // With the file closed (an open one is Busy). None when nothing had to move.
    Error Rotate(std::string_view path, uint64_t maxBytes);

    // ---- Holding a file --------------------------------------------------------------------------------------------

    // While it lives, the library's own writes, renames and removals of `path` fail with Busy (a sample streamed from
    // the card, a file shown to the user). FAT itself refuses to rename or remove an open file (CONFIG_FATFS_FS_LOCK,
    // the board's defaults); this also covers the time between two reads, and the library's other names of it.
    class FileGuard {
    public:
        explicit FileGuard(std::string_view path);
        ~FileGuard();
        FileGuard(const FileGuard&) = delete;
        FileGuard& operator=(const FileGuard&) = delete;
        // False when the path was held already (by a writer or another guard) or too many are held at once.
        bool Held() const { return held_; }

    private:
        std::string path_;
        bool held_ = false;
    };

    // The last failure of any call on the card (Io, CardLost, Full; None until one), for a status line.
    Error LastFailure();

}  // namespace CardenzaHAL::Storage::Files

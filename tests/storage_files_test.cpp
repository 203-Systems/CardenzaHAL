// storage/files.h on a folder that stands for the card (storage/card_host.h): names, folders, listing, renaming and
// removing; replacing a file whole with the power going before each step in turn (the old file or the new one is
// always whole, and the next write cleans up); names a cut rename left on one file's clusters (made here as hard
// links) kept, never removed; appending, rotating, a full card, a card that is gone, lent or lost.
#include <cassert>
#include <cstring>
#include <string>
#include <unistd.h>
#include <vector>

#include "storage/files.h"
#include "storage_card_fixture.h"

using namespace CardenzaHAL::Storage;
using namespace StorageTest;

namespace {

void NamesAndPaths()
{
    assert(Files::IsValidName("song.txt"));
    assert(Files::IsValidName("Slot 1.sav"));
    assert(Files::IsValidName("a"));
    assert(!Files::IsValidName(""));
    assert(!Files::IsValidName(std::string(65, 'a')));
    assert(Files::IsValidName(std::string(64, 'a')));
    assert(!Files::IsValidName(".hidden"));
    assert(!Files::IsValidName("trailing."));
    assert(!Files::IsValidName(" lead"));
    assert(!Files::IsValidName("trail "));
    for (const char* bad : {"a/b", "a\\b", "a:b", "a*b", "a?b", "a\"b", "a<b", "a>b", "a|b"}) assert(!Files::IsValidName(bad));
    assert(!Files::IsValidName("tab\tname"));
    assert(!Files::IsValidName("caf\xc3\xa9"));  // not ASCII
    for (const char* reserved : {"CON", "con.txt", "NUL", "aux.log", "COM1", "lpt9.txt", "PRN"}) assert(!Files::IsValidName(reserved));
    assert(Files::IsValidName("COM0") && Files::IsValidName("CONSOLE.txt") && Files::IsValidName("COM10"));
    for (const char* own : {"a.tmp", "a.TMP", "a.bak", "a.lost1", "a.lost9"}) assert(!Files::IsValidName(own));
    assert(Files::IsValidName("a.lost") && Files::IsValidName("a.lost0") && Files::IsValidName("a.tmpx"));

    assert(Files::Join("/a", "b") == "/a/b");
    assert(Files::Join("/a/", "b") == "/a/b");
    assert(Files::Join("/a", "/b") == "/a/b");
    assert(Files::Join("", "b") == "b");
    assert(Files::Join("/a", "") == "/a");

    const std::string root = FreshCard("names");
    assert(Files::Resolve("Saves/x.sav") == root + "/Apps/HostApp/Saves/x.sav");
    assert(Files::Resolve("/elsewhere/x") == "/elsewhere/x");
    assert(Files::Resolve("Saves/") == root + "/Apps/HostApp/Saves");
    for (Error error : {Error::None, Error::NoCard, Error::CardLost, Error::Lent, Error::NotFound, Error::Exists, Error::NotEmpty,
                        Error::Full, Error::TooLarge, Error::BadName, Error::BadData, Error::Io, Error::Busy, Error::NoMemory})
        assert(std::strlen(Describe(error)) > 0 && std::strlen(Describe(error)) <= 20);
    assert(std::string(Describe(Error::NoCard)) == "NO SD CARD" && std::string(Describe(Error::Full)) == "CARD FULL");
}

void Folders()
{
    const std::string root = FreshCard("folders");
    assert(Files::MakeFolders("Data/2026/12") == Error::None);
    assert(Files::Stat("Data/2026/12") == Files::Kind::Folder);
    assert(Files::MakeFolders("Data/2026/12") == Error::None);  // there already
    assert(Files::MakeFolders(root) == Error::None);            // the mount point: nothing to make
    Put(App("Data/file"), "x");
    assert(Files::MakeFolders("Data/file/below") == Error::Exists);
    uint64_t size = 0;
    assert(Files::Stat("Data/file", &size) == Files::Kind::File && size == 1);
    assert(Files::Stat("Data/none") == Files::Kind::None);

    assert(Files::HoldsFile("Data", 0));
    assert(!Files::HoldsFile("Data/2026", 0) && !Files::HoldsFile("Data/2026", 5));
    Put(App("Data/2026/12/x.csv"), "1,2\n");
    assert(!Files::HoldsFile("Data/2026", 0) && !Files::HoldsFile("Data/2026", 0) && Files::HoldsFile("Data/2026", 1));
    assert(!Files::HoldsFile("Data/missing", 3));

    assert(Files::RemoveEmptyFolder("Data/2026") == Error::NotEmpty);
    assert(Files::RemoveEmptyFolder("Data/file") == Error::BadName);
    assert(Files::RemoveEmptyFolder("Data/none") == Error::NotFound);
    assert(Files::RemoveFile("Data/2026/12/x.csv") == Error::None);
    assert(Files::RemoveEmptyFolder("Data/2026") == Error::NotEmpty);  // an empty folder in it
    assert(Files::RemoveEmptyFolder("Data/2026/12") == Error::None);
    assert(Files::RemoveEmptyFolder("Data/2026") == Error::None);
    assert(!Exists(App("Data/2026")));
}

void Listing()
{
    FreshCard("listing");
    assert(Files::MakeFolders("Projects/Old") == Error::None);
    for (const char* name : {"beta.txt", "Alpha.txt", "alpha2.txt", "gamma.txt", "Zed.txt", "song.txt.tmp", "kept.txt.bak", "kept2.txt",
                             "kept2.txt.bak", ".upload-queue", "song.lost1", "Caf?.txt"})
        Put(App(std::string("Projects/") + name), "12345");
    std::vector<Files::Entry> entries;
    std::size_t total = 0;
    assert(Files::List("Projects", entries, {}, &total) == Error::None);
    std::string names;
    for (const auto& entry : entries) names += entry.name + (entry.folder ? "/ " : " ");
    // Without case, the library's own names hidden, a lone <f>.bak shown as <f>.
    assert(names == "Alpha.txt alpha2.txt beta.txt Caf?.txt gamma.txt kept.txt kept2.txt Old/ Zed.txt ");
    assert(total == 9);
    assert(entries[3].unreadableName && !entries[0].unreadableName);
    assert(entries[0].size == 0);  // sizes not asked for

    Files::ListOptions options;
    options.limit = 3;
    options.sizes = true;
    assert(Files::List("Projects", entries, options, &total) == Error::None);
    assert(entries.size() == 3 && total == 9 && entries[0].name == "Alpha.txt" && entries[2].name == "beta.txt" && entries[0].size == 5);
    options.limit = 256;
    options.internal = true;
    assert(Files::List("Projects", entries, options, &total) == Error::None && total == 13);
    options.limit = 0;
    assert(Files::List("Projects", entries, options, &total) == Error::None && entries.empty() && total == 13);
    assert(Files::List("Nowhere", entries) == Error::NotFound);
}

// The whole file is <f> or <f>.bak: what ReadAtomic gives.
std::string Read(const std::string& path)
{
    std::string text;
    const Error error = Files::ReadAtomic(path, text, 1 << 20);
    return error == Error::None ? text : std::string("<") + Describe(error) + ">";
}

void Replacing()
{
    FreshCard("replacing");
    assert(Files::WriteAtomic("a.txt", "first") == Error::None);
    assert(Contents(App("a.txt")) == "first" && Names(App("")) == "a.txt");
    assert(Files::WriteAtomic("a.txt", "second") == Error::None);
    assert(Contents(App("a.txt")) == "second" && Names(App("")) == "a.txt");
    Files::WriteOptions keep;
    keep.keepPrevious = true;
    assert(Files::WriteAtomic("a.txt", "third", keep) == Error::None);
    assert(Contents(App("a.txt")) == "third" && Contents(App("a.txt.bak")) == "second");
    // A later plain write removes the backup it finds (Synth's scheme: a stale .bak goes).
    assert(Files::WriteAtomic("a.txt", "fourth") == Error::None);
    assert(Names(App("")) == "a.txt" && Read("a.txt") == "fourth");
    assert(Files::WriteAtomic("empty.txt", "") == Error::None && Read("empty.txt").empty());

    std::string text;
    assert(Files::ReadAtomic("a.txt", text, 5) == Error::TooLarge);
    assert(Files::ReadAtomic("a.txt", text, 6) == Error::None && text == "fourth");
    assert(Files::ReadAtomic("none.txt", text, 6) == Error::NotFound);
    char buffer[8] = {};
    std::size_t size = 0;
    assert(Files::ReadAtomic("a.txt", buffer, 5, &size) == Error::TooLarge);
    assert(Files::ReadAtomic("a.txt", buffer, sizeof(buffer), &size) == Error::None && size == 6 && std::memcmp(buffer, "fourth", 6) == 0);

    // Readers take <f>.bak when <f> is missing, never <f>.tmp.
    Put(App("b.txt.tmp"), "half writ");
    assert(Read("b.txt") == "<NOT FOUND>");
    Put(App("b.txt.bak"), "previous");
    assert(Read("b.txt") == "previous");
    Error why = Error::Io;
    const int fd = Files::OpenForReading("b.txt", &why);
    assert(fd >= 0 && why == Error::None);
    char got[16] = {};
    assert(::read(fd, got, sizeof(got)) == 8 && std::string(got) == "previous");
    ::close(fd);
    assert(Files::OpenForReading("c.txt", &why) < 0 && why == Error::NotFound);
    // The next write puts the new file in place and cleans up both.
    assert(Files::WriteAtomic("b.txt", "new") == Error::None);
    assert(Contents(App("b.txt")) == "new" && !Exists(App("b.txt.bak")) && !Exists(App("b.txt.tmp")));

    // The library's own names are not files a firmware writes; a missing folder is NotFound.
    assert(Files::WriteAtomic("x.tmp", "x") == Error::BadName && Files::WriteAtomic("x.bak", "x") == Error::BadName);
    assert(Files::WriteAtomic("Nowhere/x.txt", "x") == Error::NotFound);
    assert(Files::WriteAtomic("", "x") == Error::BadName);
    assert(HostCard::IoBlocksHeld() == 0);
}

// The power goes before each change of a replacement in turn; after the start that follows, the file is the old one or
// the new one, whole, and one more write leaves the new file alone.
void PowerCuts(bool existed, bool keepPrevious)
{
    const char* name = existed ? (keepPrevious ? "cuts-keep" : "cuts") : "cuts-new";
    FreshCard(name);
    Files::WriteOptions options;
    options.keepPrevious = keepPrevious;
    // How many changes a replacement takes.
    if (existed) assert(Files::WriteAtomic("f.dat", "OLD") == Error::None);
    int before = HostCard::Operations();
    assert(Files::WriteAtomic("f.dat", "NEW CONTENTS", options) == Error::None);
    const int steps = HostCard::Operations() - before;
    // open .tmp, write, fsync, close, (rename <f> to .bak,) rename .tmp to <f>, (remove .bak)
    assert(steps == (existed ? (keepPrevious ? 6 : 7) : 5));
    for (int cut = 0; cut <= steps; ++cut)
    {
        FreshCard(name);
        if (existed) assert(Files::WriteAtomic("f.dat", "OLD") == Error::None);
        HostCard::CutPowerAfter(cut);
        const Error error = Files::WriteAtomic("f.dat", "NEW CONTENTS", options);
        const bool wasCut = HostCard::PowerCut();
        assert(wasCut == (cut < steps));
        // The step where it was cut: the card stopped answering (the operation's own failure, or one after it).
        assert(wasCut ? error == Error::CardLost || error == Error::None : error == Error::None);
        HostCard::RestorePower();
        HostCard::SetPresent(true);
        const std::string text = Read("f.dat");
        if (existed) assert(text == "OLD" || text == "NEW CONTENTS");
        else assert(text == "<NOT FOUND>" || text == "NEW CONTENTS");
        if (error == Error::None) assert(text == "NEW CONTENTS");
        // Listing shows the one file (or none), never the library's names.
        std::vector<Files::Entry> entries;
        assert(Files::List("", entries) == Error::None);
        assert(entries.size() == (text == "<NOT FOUND>" ? 0u : 1u));
        // The next write succeeds and leaves only the file (and its backup when kept), nothing quarantined.
        assert(Files::WriteAtomic("f.dat", "AFTER", options) == Error::None);
        assert(Read("f.dat") == "AFTER" && !Exists(App("f.dat.tmp")));
        assert(keepPrevious || !Exists(App("f.dat.bak")));
        assert(!Exists(App("f.dat.lost1")) && HostCard::Warnings().empty());
    }
    assert(HostCard::IoBlocksHeld() == 0);
}

// Two names on one file's clusters, as a rename the power cut leaves them on FAT (hard links here): the stale name is
// renamed to <f>.lostN and logged, never removed, and the file the firmware wrote is in place.
void SharedClusters()
{
    // A stale .bak that is <f> itself (cut inside rename(<f>, <f>.bak)).
    FreshCard("shared-bak");
    Put(App("f.dat"), "OLD");
    assert(::link(App("f.dat").c_str(), App("f.dat.bak").c_str()) == 0);
    assert(Files::WriteAtomic("f.dat", "NEW") == Error::None);
    assert(Contents(App("f.dat")) == "NEW" && !Exists(App("f.dat.bak")));
    assert(Exists(App("f.dat.lost1")) && Exists(App("f.dat.lost2")) && SameFile(App("f.dat.lost1"), App("f.dat.lost2")));
    assert(Contents(App("f.dat.lost1")) == "OLD" && HostCard::Warnings().size() == 2);
    // Later writes are ordinary; the kept names stay for the user's disk check.
    assert(Files::WriteAtomic("f.dat", "NEWER") == Error::None);
    assert(Names(App("")) == "f.dat f.dat.lost1 f.dat.lost2" && Read("f.dat") == "NEWER");
    std::vector<Files::Entry> entries;
    assert(Files::List("", entries) == Error::None && entries.size() == 1);

    // A stale .tmp that is <f> (cut inside rename(<f>.tmp, <f>)).
    FreshCard("shared-tmp");
    Put(App("f.dat"), "WRITTEN");
    assert(::link(App("f.dat").c_str(), App("f.dat.tmp").c_str()) == 0);
    assert(Read("f.dat") == "WRITTEN");
    assert(Files::WriteAtomic("f.dat", "NEW") == Error::None);
    assert(Contents(App("f.dat")) == "NEW" && !Exists(App("f.dat.tmp")) && !Exists(App("f.dat.bak")));
    assert(SameFile(App("f.dat.lost1"), App("f.dat.lost2")) && Contents(App("f.dat.lost2")) == "WRITTEN");

    // A stale .tmp that is the stale .bak, <f> missing.
    FreshCard("shared-tmp-bak");
    Put(App("f.dat.bak"), "BACKUP");
    assert(::link(App("f.dat.bak").c_str(), App("f.dat.tmp").c_str()) == 0);
    assert(Read("f.dat") == "BACKUP");
    assert(Files::WriteAtomic("f.dat", "NEW") == Error::None);
    assert(Contents(App("f.dat")) == "NEW" && !Exists(App("f.dat.bak")) && !Exists(App("f.dat.tmp")));
    assert(SameFile(App("f.dat.lost1"), App("f.dat.lost2")) && Contents(App("f.dat.lost1")) == "BACKUP");

    // Removing a file with a shared backup keeps the backup's clusters too.
    FreshCard("shared-remove");
    Put(App("g.dat"), "G");
    assert(::link(App("g.dat").c_str(), App("g.dat.bak").c_str()) == 0);
    assert(Files::RemoveFile("g.dat") == Error::None);
    // (the file itself is the same clusters as the kept backup: it is kept too, out of the way)
    assert(!Exists(App("g.dat")) && !Exists(App("g.dat.bak")) && Contents(App("g.dat.lost1")) == "G" &&
           SameFile(App("g.dat.lost1"), App("g.dat.lost2")));
    // ... and renaming one leaves it where it is (the log asked for a disk check).
    FreshCard("shared-rename");
    Put(App("h.dat"), "H");
    assert(::link(App("h.dat").c_str(), App("h.dat.tmp").c_str()) == 0);
    assert(Files::Rename("h.dat", "i.dat") == Error::BadData);
    assert(Exists(App("h.dat")) && Exists(App("h.dat.lost1")) && !Exists(App("i.dat")));

    // Different files are no false alarm on a computer (inodes); empty ones share nothing.
    FreshCard("not-shared");
    Put(App("f.dat"), "SAME");
    Put(App("f.dat.bak"), "SAME");
    Put(App("e.dat"), "");
    Put(App("e.dat.tmp"), "");
    assert(Files::WriteAtomic("f.dat", "NEW") == Error::None && Files::WriteAtomic("e.dat", "E") == Error::None);
    assert(Names(App("")) == "e.dat f.dat" && HostCard::Warnings().empty());
}

void RemovingAndRenaming()
{
    FreshCard("rename");
    assert(Files::WriteAtomic("a.txt", "A") == Error::None);
    Put(App("a.txt.bak"), "old A");
    Put(App("a.txt.tmp"), "half");
    assert(Files::RemoveFile("a.txt") == Error::None);
    assert(Names(App("")).empty());
    assert(Files::RemoveFile("a.txt") == Error::None);  // missing: fine
    assert(Files::MakeFolders("Dir") == Error::None);
    assert(Files::RemoveFile("Dir") == Error::BadName);
    assert(Files::RemoveFile("a.txt.bak") == Error::BadName);

    assert(Files::WriteAtomic("a.txt", "A") == Error::None);
    assert(Files::WriteAtomic("b.txt", "B") == Error::None);
    assert(Files::Rename("a.txt", "b.txt") == Error::Exists && Read("b.txt") == "B");
    assert(Files::Rename("none.txt", "c.txt") == Error::NotFound);
    assert(Files::Rename("a.txt", "Missing/c.txt") == Error::NotFound);
    Put(App("a.txt.bak"), "older A");
    assert(Files::Rename("a.txt", "c.txt") == Error::None);
    // What an interrupted write left beside the old name does not bring it back.
    assert(Read("c.txt") == "A" && Read("a.txt") == "<NOT FOUND>" && Names(App("")) == "Dir b.txt c.txt");
    assert(Files::Rename("c.txt", "c.txt") == Error::None);
    assert(Files::Rename("c.txt", "c.bak") == Error::BadName);
    assert(Files::Rename("Dir", "Folder") == Error::None && Files::Stat("Folder") == Files::Kind::Folder);
    // A name that changes only in case (two names on a computer's file system, one on FAT): renamed.
    assert(Files::Rename("c.txt", "C.txt") == Error::None && Read("C.txt") == "A");
}

void Writer()
{
    FreshCard("writer");
    assert(Files::WriteAtomic("w.bin", "previous") == Error::None);
    {
        Files::AtomicWriter writer;
        assert(writer.Begin("w.bin") == Error::None && writer.IsOpen());
        // Another writer, remover or renamer of the same name meanwhile: Busy, nothing waits.
        assert(Files::WriteAtomic("w.bin", "x") == Error::Busy && Files::RemoveFile("w.bin") == Error::Busy);
        assert(Files::Rename("w.bin", "v.bin") == Error::Busy);
        Files::AtomicWriter second;
        assert(second.Begin("W.BIN") == Error::Busy);  // FAT ignores case
        std::string expected(16, 'H');                 // a header written again at the end
        assert(writer.Write(expected.data(), expected.size()) == Error::None);
        for (int i = 0; i < 1000; ++i)
        {
            const std::string piece = std::to_string(i) + ",";
            expected += piece;
            assert(writer.Write(piece.data(), piece.size()) == Error::None);
        }
        const std::string large(10000, 'L');
        expected += large;
        assert(writer.Write(large.data(), large.size()) == Error::None);
        assert(writer.WriteAt(0, "RIFF0123", 8) == Error::None);
        expected.replace(0, 8, "RIFF0123");
        // At the end: an append; past it: refused.
        assert(writer.WriteAt(writer.Size(), "END", 3) == Error::None);
        expected += "END";
        assert(writer.WriteAt(writer.Size() + 1, "X", 1) == Error::BadData);
        assert(writer.Size() == expected.size());
        assert(Read("w.bin") == "previous");  // nothing changes before Commit
        assert(writer.Commit() == Error::None && !writer.IsOpen());
        assert(Read("w.bin") == expected);
    }
    {
        Files::AtomicWriter writer;
        assert(writer.Begin("w.bin") == Error::None);
        assert(writer.Write("abandoned", 9) == Error::None);
    }  // destroyed before Commit: aborted
    assert(Names(App("")) == "w.bin" && Read("w.bin").size() > 10000);
    Files::AtomicWriter writer;
    assert(writer.Begin("w.bin") == Error::None);
    writer.Abort();
    assert(Names(App("")) == "w.bin" && writer.Commit() == Error::BadData);
    assert(HostCard::IoBlocksHeld() == 0);
}

void FullCard()
{
    FreshCard("full");
    assert(Files::WriteAtomic("f.txt", "OLD") == Error::None);
    HostCard::SetWriteLimit(10);
    const std::string big(100, 'x');
    assert(Files::WriteAtomic("f.txt", big) == Error::Full);
    assert(Read("f.txt") == "OLD" && Names(App("")) == "f.txt" && Files::LastFailure() == Error::Full);
    HostCard::SetWriteLimit(-1);

    // A known free space refuses before anything is written; reserveBytes adds a margin.
    HostCard::SetFreeBytes(50);
    const int before = HostCard::Operations();
    assert(Files::WriteAtomic("f.txt", big) == Error::Full && HostCard::Operations() == before);
    assert(Files::WriteAtomic("f.txt", "small") == Error::None && HostCard::FreeBytes() == 50 - 2);  // 5 replaced 3
    HostCard::SetFreeBytes(1024 * 1024 + 100);
    Files::WriteOptions reserve;
    reserve.reserveBytes = 200;
    assert(Files::WriteAtomic("g.txt", "g", reserve) == Error::Full);
    reserve.reserveBytes = 100;
    assert(Files::WriteAtomic("g.txt", "g", reserve) == Error::None);
    assert(Files::RemoveFile("g.txt") == Error::None && HostCard::FreeBytes() == 1024 * 1024 + 100);
}

void NoCardLentLost()
{
    FreshCard("no-card");
    assert(Files::WriteAtomic("f.txt", "F") == Error::None && Files::MakeFolders("D") == Error::None);
    const int before = HostCard::Operations();
    for (const bool lent : {false, true})
    {
        HostCard::SetPresent(!lent ? false : true);
        HostCard::SetLent(lent);
        const Error expected = lent ? Error::Lent : Error::NoCard;
        std::string text;
        std::vector<Files::Entry> entries;
        Files::AtomicWriter writer;
        Files::Appender appender;
        assert(Files::WriteAtomic("f.txt", "G") == expected && Files::ReadAtomic("f.txt", text, 10) == expected);
        assert(Files::RemoveFile("f.txt") == expected && Files::Rename("f.txt", "g.txt") == expected);
        assert(Files::MakeFolders("E") == expected && Files::RemoveEmptyFolder("D") == expected);
        assert(Files::List("", entries) == expected && Files::Stat("f.txt") == Files::Kind::None && !Files::HoldsFile("", 1));
        assert(writer.Begin("f.txt") == expected && appender.Open("log.txt") == expected);
        assert(Files::Rotate("f.txt", 0) == expected && Files::OpenForReading("f.txt") < 0);
        assert(HostCard::Operations() == before);
    }
    HostCard::SetLent(false);
    HostCard::SetPresent(true);
    // Paths off the card are a computer's plain files: no card needed.
    HostCard::SetPresent(false);
    const std::string outside = Base() + "/storage-outside.txt";
    assert(Files::WriteAtomic(outside, "plain") == Error::None && Read(outside) == "plain");
    assert(Files::RemoveFile(outside) == Error::None);
    HostCard::SetPresent(true);

    // The card stops answering in the middle: CardLost, and the card is retired (NoCard after it).
    HostCard::CutPowerAfter(1);
    assert(Files::WriteAtomic("f.txt", "lost") == Error::CardLost && HostCard::AnswersAsked() >= 1);
    assert(Files::LastFailure() == Error::CardLost);
    HostCard::RestorePower();
    assert(Files::WriteAtomic("f.txt", "x") == Error::NoCard);
    HostCard::SetPresent(true);
    assert(Read("f.txt") == "F");
}

void Appending()
{
    FreshCard("appender");
    assert(Files::MakeFolders("Logs") == Error::None);
    HostCard::SetNowMs(1000);
    Files::Appender log;
    assert(log.Open("Logs/log.txt", 1000, 512) == Error::None && log.IsOpen() && log.Size() == 0);
    Files::Appender other;
    assert(other.Open("Logs/log.txt") == Error::Busy && Files::WriteAtomic("Logs/log.txt", "x") == Error::Busy);
    std::string expected;
    for (int i = 0; i < 100; ++i)
    {
        const std::string line = "line " + std::to_string(i) + "\n";
        expected += line;
        assert(log.Append(line) == Error::None);
    }
    // Whole blocks went out; the rest waits in the block until a sync.
    assert(log.Size() == expected.size() && Contents(App("Logs/log.txt")).size() == expected.size() / 512 * 512);
    HostCard::AdvanceMs(1000);
    assert(log.Append("x\n") == Error::None);  // a second since the last sync: synced
    expected += "x\n";
    assert(Contents(App("Logs/log.txt")) == expected);
    const std::string large(2000, 'L');
    assert(log.Append(large) == Error::None && log.Sync() == Error::None);
    expected += large;
    assert(Contents(App("Logs/log.txt")) == expected);
    assert(log.Close() == Error::None && !log.IsOpen() && log.Close() == Error::None);
    // Opened again: it goes on at the end.
    assert(log.Open("Logs/log.txt") == Error::None && log.Size() == expected.size());
    assert(log.Append("more\n") == Error::None && log.Close() == Error::None);
    expected += "more\n";
    assert(Contents(App("Logs/log.txt")) == expected);

    // A full card: Full, kept, and what was written stays.
    assert(log.Open("Logs/log.txt", 1000, 512) == Error::None);
    HostCard::SetWriteLimit(100);
    const std::string chunk(300, 'c');
    assert(log.Append(chunk) == Error::None);  // in the block
    assert(log.Append(chunk) == Error::Full && log.Append("x") == Error::Full);
    HostCard::SetWriteLimit(-1);
    (void)log.Close();
    assert(Contents(App("Logs/log.txt")).size() == expected.size() + 100);

    // Rotation: over the limit log.txt becomes log.1.txt (the older one goes); under it nothing moves.
    FreshCard("rotate");
    assert(Files::MakeFolders("Logs") == Error::None);
    Put(App("Logs/log.txt"), std::string(100, 'a'));
    assert(Files::Rotate("Logs/log.txt", 100) == Error::None && Exists(App("Logs/log.txt")));
    Put(App("Logs/log.1.txt"), "oldest");
    Put(App("Logs/log.txt"), std::string(101, 'b'));
    assert(Files::Rotate("Logs/log.txt", 100) == Error::None);
    assert(!Exists(App("Logs/log.txt")) && Contents(App("Logs/log.1.txt")) == std::string(101, 'b'));
    Put(App("Logs/trace"), "123");
    assert(Files::Rotate("Logs/trace", 1) == Error::None && Contents(App("Logs/trace.1")) == "123");
    assert(Files::Rotate("Logs/none.txt", 1) == Error::None);
    // An open log is Busy.
    assert(log.Open("Logs/log.txt") == Error::None && log.Append(std::string(200, 'z')) == Error::None && log.Sync() == Error::None);
    assert(Files::Rotate("Logs/log.txt", 10) == Error::Busy);
    (void)log.Close();
    assert(Files::Rotate("Logs/log.txt", 10) == Error::None && Contents(App("Logs/log.1.txt")).size() == 200);
    assert(HostCard::IoBlocksHeld() == 0);
}

void Guards()
{
    FreshCard("guards");
    assert(Files::WriteAtomic("s.wav", "RIFF") == Error::None);
    {
        Files::FileGuard guard("s.wav");
        assert(guard.Held());
        Files::FileGuard again("S.WAV");
        assert(!again.Held());
        assert(Files::WriteAtomic("s.wav", "x") == Error::Busy && Files::RemoveFile("s.wav") == Error::Busy);
        assert(Files::Rename("s.wav", "t.wav") == Error::Busy && Files::Rename("u.wav", "s.wav") == Error::Busy);
        std::string text;
        assert(Files::ReadAtomic("s.wav", text, 10) == Error::None && text == "RIFF");  // reading is fine
    }
    assert(Files::RemoveFile("s.wav") == Error::None);
}

}  // namespace

int main(int argc, char** argv)
{
    Begin(argc, argv);
    NamesAndPaths();
    Folders();
    Listing();
    Replacing();
    for (const bool existed : {true, false})
        for (const bool keep : {false, true}) PowerCuts(existed, keep);
    SharedClusters();
    RemovingAndRenaming();
    Writer();
    FullCard();
    NoCardLentLost();
    Appending();
    Guards();
    std::puts("storage files: all passed");
    return 0;
}

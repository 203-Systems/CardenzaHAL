// storage/settings_file.h: CardenzaSynth's settings format (byte for byte), a store's edits merged into a file changed
// elsewhere, files too large to be settings, 300 keys, no card, the backup read when the file is missing, and the write
// a second after the last change (retried every 5 s) on the card's task, run here by HostCard::RunIoJobs.
#include <cassert>
#include <string>

#include "storage/settings_file.h"
#include "storage_card_fixture.h"

using namespace CardenzaHAL::Storage;
using namespace StorageTest;

namespace {

void Text()
{
    using namespace SettingsText;
    assert(IsValidKey("sys.volume") && IsValidKey("a") && IsValidKey("0x") && IsValidKey(std::string(48, 'k')));
    assert(!IsValidKey("") && !IsValidKey(std::string(49, 'k')) && !IsValidKey("Upper") && !IsValidKey(".dot") &&
           !IsValidKey("_under") && !IsValidKey("a b") && !IsValidKey("a-b"));
    assert(IsValidValue("") && IsValidValue("a b") && IsValidValue(std::string(200, 'v')));
    assert(!IsValidValue(std::string(201, 'v')) && !IsValidValue(" lead") && !IsValidValue("trail ") && !IsValidValue("tab\t") &&
           !IsValidValue("caf\xc3\xa9"));

    std::size_t rejected = 0;
    const auto entries = Parse("# comment\r\n\nb=2\n  a = one two  \r\nnot a line\nBad=1\nb=3\nc=\nd=x\x7f\n=5\n", &rejected);
    // A repeated key keeps its first place and its last value; bad lines are skipped and counted.
    assert(entries.size() == 3 && entries[0] == Entry("b", "3") && entries[1] == Entry("a", "one two") && entries[2] == Entry("c", ""));
    assert(rejected == 4);

    // 300 keys: the first 256 are kept.
    std::string many;
    for (int i = 0; i < 300; ++i) many += "k" + std::to_string(i) + "=" + std::to_string(i) + "\n";
    const auto kept = Parse(many, &rejected);
    assert(kept.size() == kMaxEntries && rejected == 44 && kept.back() == Entry("k255", "255"));

    // CardenzaSynth's FormatSettings: "# " header lines, then key=value lines.
    assert(Format({{"a", "1"}, {"b", ""}}, "Cardenza settings: system (storage protocol 2)\nkey=value per line; unknown keys are kept") ==
           "# Cardenza settings: system (storage protocol 2)\n# key=value per line; unknown keys are kept\na=1\nb=\n");
    assert(Format({}, "") == "");
}

void Store()
{
    FreshCard("settings");
    SettingsFile store("Settings/game.cfg");
    assert(!store.Loaded());
    assert(store.GetInt("level", 7) == 7 && store.Loaded() && !store.Dirty());  // no file: the defaults
    assert(store.SetInt("level", 3) && store.SetBool("sound", true) && store.SetString("name", "ADA"));
    assert(!store.SetString("Bad Key", "x") && !store.SetString("ok", " padded") && !store.SetString("ok", std::string(201, 'x')));
    assert(store.Dirty() && store.GetInt("level", 0) == 3 && store.GetBool("sound", false) && store.GetString("name") == "ADA");
    const uint32_t revision = store.Revision();
    assert(store.SetInt("level", 3) && store.Revision() == revision);  // the same value: no change
    assert(!Exists(App("Settings")));
    // Flush makes the folder and writes Synth's format.
    assert(store.Flush() == Error::None && !store.Dirty());
    assert(Contents(App("Settings/game.cfg")) ==
           "# Cardenza settings: game.cfg\n# key=value per line; unknown keys are kept\nlevel=3\nsound=1\nname=ADA\n");
    assert(Names(App("Settings")) == "game.cfg");

    // Reading tolerates what it does not know and keeps it.
    Put(App("Settings/game.cfg"), "# by hand\nname = BOB\nother.key=kept\nbroken line\nlevel=x12\nsound=off\n");
    store.Load();
    assert(store.GetString("name") == "BOB" && store.GetString("other.key") == "kept" && store.GetInt("level", -1) == -1);
    assert(!store.GetBool("sound", true) && store.Has("other.key") && !store.Has("broken"));
    assert(store.GetInt("level", 5, 0, 10) == 5);
    assert(store.SetString("level", "12") && store.GetInt("level", 5, 0, 10) == 5 && store.GetInt("level", 5) == 12);
    store.SetHeader("My game\nversion 2");
    assert(store.Flush() == Error::None);
    assert(Contents(App("Settings/game.cfg")) == "# My game\n# version 2\nname=BOB\nother.key=kept\nlevel=12\nsound=off\n");
}

// The file changes behind the store between an edit and its write: only the edits go in, the rest is the card's.
void Merge()
{
    FreshCard("merge");
    assert(Files::MakeFolders("Settings") == Error::None);
    Put(App("Settings/app.cfg"), "a=1\nb=2\nc=3\n");
    SettingsFile store("Settings/app.cfg", "merge");
    assert(store.GetInt("a", 0) == 1);
    assert(store.SetInt("b", 20) && store.Remove("c") && store.SetInt("d", 4));
    assert(!store.Has("c") && store.Remove("c") && store.Remove("never.there"));
    // A computer changes a and c and adds e meanwhile.
    Put(App("Settings/app.cfg"), "a=100\nc=300\ne=5\n");
    assert(store.Flush() == Error::None);
    assert(Contents(App("Settings/app.cfg")) ==
           "# Cardenza settings: merge\n# key=value per line; unknown keys are kept\na=100\ne=5\nb=20\nd=4\n");
    assert(store.GetInt("a", 0) == 100 && store.GetInt("e", 0) == 5 && !store.Has("c"));

    // RefreshFromCard keeps the edits not written yet on top of what the card has now.
    assert(store.SetInt("a", 1));
    Put(App("Settings/app.cfg"), "a=7\nf=6\n");
    assert(store.RefreshFromCard());
    assert(store.GetInt("a", 0) == 1 && store.GetInt("f", 0) == 6 && !store.Has("b") && store.Dirty());

    // Only <f>.bak (a write cut between its renames): read from there; the write puts <f> back.
    FreshCard("merge-bak");
    assert(Files::MakeFolders("Settings") == Error::None);
    Put(App("Settings/app.cfg.bak"), "x=1\n");
    Put(App("Settings/app.cfg.tmp"), "x=half");
    SettingsFile recovered("Settings/app.cfg");
    assert(recovered.GetInt("x", 0) == 1 && recovered.SetInt("y", 2) && recovered.Flush() == Error::None);
    assert(Names(App("Settings")) == "app.cfg" && Contents(App("Settings/app.cfg")).find("x=1\ny=2\n") != std::string::npos);
}

void Limits()
{
    // Over 16 KB: not settings this code wrote. Neither read nor replaced, said once, the edits kept.
    FreshCard("large");
    assert(Files::MakeFolders("Settings") == Error::None);
    const std::string large = "a=1\n" + std::string(SettingsText::kMaxFileBytes, '#') + "\n";
    Put(App("Settings/app.cfg"), large);
    SettingsFile store("Settings/app.cfg");
    assert(!store.Has("a"));
    assert(store.SetInt("b", 2) && store.Flush() == Error::TooLarge && store.Flush() == Error::TooLarge);
    assert(Contents(App("Settings/app.cfg")) == large && store.Dirty() && HostCard::Warnings().size() == 1);
    assert(HostCard::AnswersAsked() == 0);  // no card failure
    assert(!store.RefreshFromCard());
    // Exactly 16 KB is still settings.
    Put(App("Settings/app.cfg"), "a=1\n" + std::string(SettingsText::kMaxFileBytes - 4, '\n'));
    assert(store.RefreshFromCard() && store.GetInt("a", 0) == 1 && store.Flush() == Error::None);

    // 300 keys: 256 in a store; a new key past them is refused, a known one still changes.
    FreshCard("keys");
    SettingsFile keys("Settings/keys.cfg");
    for (int i = 0; i < 300; ++i) assert(keys.SetInt("k" + std::to_string(i), i) == (i < 256));
    assert(keys.Entries().size() == 256 && keys.SetInt("k0", -1));
    // 256 keys with long values are more than 16 KB: TooLarge, nothing written.
    for (int i = 0; i < 100; ++i) assert(keys.SetString("k" + std::to_string(i), std::string(200, 'v')));
    assert(keys.Flush() == Error::TooLarge && !Exists(App("Settings/keys.cfg")));
    for (int i = 0; i < 100; ++i) assert(keys.SetInt("k" + std::to_string(i), i));
    assert(keys.Flush() == Error::None);
    SettingsFile again("Settings/keys.cfg");
    assert(again.Entries().size() == 256 && again.GetInt("k255", 0) == 255);

    // A folder where the file goes: an error, not an empty store to write over.
    FreshCard("folder");
    assert(Files::MakeFolders("Settings/app.cfg") == Error::None);
    SettingsFile blocked("Settings/app.cfg");
    assert(blocked.SetInt("a", 1) && blocked.Flush() != Error::None && blocked.Dirty());
}

void NoCard()
{
    FreshCard("settings-no-card");
    assert(Files::MakeFolders("Settings") == Error::None);
    Put(App("Settings/app.cfg"), "a=1\n");
    HostCard::SetPresent(false);
    SettingsFile store("Settings/app.cfg");
    assert(store.GetInt("a", 9) == 9);  // no card: the defaults
    assert(store.SetInt("b", 2) && store.Flush() == Error::NoCard && store.Dirty());
    assert(!store.RefreshFromCard());
    HostCard::SetLent(true);
    HostCard::SetPresent(true);
    assert(store.Flush() == Error::Lent && store.Dirty());
    HostCard::SetLent(false);
    // The card back: the edits go in, the card's keys stay.
    assert(store.RefreshFromCard() && store.GetInt("a", 0) == 1);
    assert(store.Flush() == Error::None && Contents(App("Settings/app.cfg")).find("a=1\nb=2\n") != std::string::npos);

    // The power going in the middle of a write: the old file or the new one is read, and the edits wait.
    for (int cut = 0; cut < 7; ++cut)
    {
        FreshCard("settings-cut");
        assert(Files::MakeFolders("Settings") == Error::None);
        Put(App("Settings/app.cfg"), "a=1\n");
        SettingsFile cutStore("Settings/app.cfg");
        assert(cutStore.SetInt("a", 2));
        HostCard::CutPowerAfter(cut);
        const Error error = cutStore.Flush();
        HostCard::RestorePower();
        HostCard::SetPresent(true);
        SettingsFile reader("Settings/app.cfg");
        const int a = reader.GetInt("a", 0);
        assert(a == 1 || a == 2);
        if (error != Error::None) assert(cutStore.Dirty());
        assert(cutStore.Flush() == Error::None && SettingsFile("Settings/app.cfg").GetInt("a", 0) == 2);
    }
}

void WriteBehind()
{
    // The rule alone.
    assert(SettingsFile::WriteWait(0, false, 0) == 1000 && SettingsFile::WriteWait(999, false, 0) == 1 &&
           SettingsFile::WriteWait(1000, false, 0) == 0 && SettingsFile::WriteWait(5000, false, 0) == 0);
    assert(SettingsFile::WriteWait(1000, true, 0) == 5000 && SettingsFile::WriteWait(9000, true, 4999) == 1 &&
           SettingsFile::WriteWait(9000, true, 5000) == 0 && SettingsFile::WriteWait(10, true, 4995) == 990);

    FreshCard("write-behind");
    HostCard::SetNowMs(10000);
    SettingsFile store("Settings/game.cfg");
    Register(store);
    assert(store.WriteWaitMs(10000) == SettingsFile::kNever);
    assert(store.SetInt("score", 1));
    // The card's task looked and asked to be woken a second later.
    assert(HostCard::IoWakeInMs() == 1000 && !Exists(App("Settings/game.cfg")));
    HostCard::AdvanceMs(600);
    assert(store.SetInt("score", 2) && HostCard::IoWakeInMs() == 1000);
    HostCard::AdvanceMs(400);
    HostCard::RunIoJobs();  // the first wake-up: 400 ms after the last change, not yet
    assert(!Exists(App("Settings/game.cfg")) && HostCard::IoWakeInMs() == 600);
    HostCard::AdvanceMs(600);
    HostCard::RunIoJobs();
    assert(SettingsFile("Settings/game.cfg").GetInt("score", 0) == 2 && !store.Dirty() && HostCard::IoWakeInMs() == -1);

    // No card: tried a second after the change, then every 5 s, the edits kept meanwhile.
    HostCard::SetPresent(false);
    assert(store.SetInt("score", 3));
    HostCard::AdvanceMs(1000);
    HostCard::RunIoJobs();
    assert(store.Dirty() && HostCard::IoWakeInMs() == 5000);
    HostCard::AdvanceMs(4999);
    HostCard::RunIoJobs();
    assert(store.Dirty() && HostCard::IoWakeInMs() == 1);
    HostCard::SetPresent(true);
    HostCard::AdvanceMs(1);
    HostCard::RunIoJobs();
    assert(!store.Dirty() && SettingsFile("Settings/game.cfg").GetInt("score", 0) == 3);

    // FlushAll writes every registered store now; an unregistered store is left to its own Flush.
    SettingsFile other("Settings/other.cfg");
    assert(store.SetInt("score", 4) && other.SetInt("x", 1));
    assert(FlushAll() == Error::None && !store.Dirty() && other.Dirty());
    HostCard::RunIoJobs();
    Unregister(store);
    assert(store.SetInt("score", 5) && HostCard::IoWakeInMs() == -1 && FlushAll() == Error::None && store.Dirty());

    // AppSettings: Settings/app.cfg in the firmware's folder, registered.
    SettingsFile& app = AppSettings();
    assert(app.Path() == "Settings/app.cfg");
    assert(app.SetInt("starts", app.GetInt("starts", 0) + 1) && HostCard::IoWakeInMs() == 1000);
    assert(FlushAll() == Error::None);
    assert(Contents(App("Settings/app.cfg")) == "# Cardenza settings: HostApp\n# key=value per line; unknown keys are kept\nstarts=1\n");
    // A card put back: every registered store reads it again.
    Put(App("Settings/app.cfg"), "starts=41\n");
    assert(RefreshAllFromCard() && app.GetInt("starts", 0) == 41);
}

}  // namespace

int main(int argc, char** argv)
{
    Begin(argc, argv);
    Text();
    Store();
    Merge();
    Limits();
    NoCard();
    WriteBehind();
    std::puts("storage settings: all passed");
    return 0;
}

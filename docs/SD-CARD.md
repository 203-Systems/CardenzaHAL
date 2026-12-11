# The SD card's layout

[中文](SD-CARD.zh-CN.md)

Every firmware on a Cardenza shares one SD card with the 203 Launcher and with each other (the user's
decision, 2026-11-23). Nothing is kept at the card's root: the Launcher has one folder, every firmware one of its
own, and the user's screenshots one (the user, 2026-11-24).

```
/sdcard/                      the card (FAT, mounted by CardenzaHAL::Init: storage/storage.h)
  Launcher/                   the 203 Launcher's: its downloads, its settings file, backups, the font pack
  Apps/
    <AppName>/                one firmware's (storage/app_dir.h: Storage::AppDir())
      Settings/               its settings files: app.cfg (Storage::AppSettings()), <name>.cfg for more
      Saves/                  what the user saves and loads by choice: game slots, projects, documents
      Data/                   its own working data (a database, a measurement series, an index)
      Session/                working state restored at the next start (an autosave): safe to lose
      Cache/                  what it can make again: it or the user may delete it any time
      Logs/                   log.txt (and log.1.txt, the one before)
      Exports/                files made for a computer (CSV, WAV, PNG, TXT), never read back
      <Kind>/                 what the user puts there for this firmware alone, made at the start so they
                              find it (Cardenza Synth: SoundFonts/, Voices/)
    CardenzaSynth/            for example Cardenza Synth's
  screenshot/                 the user's screenshots, from every firmware and the Launcher (HOME + space)
    2026-11-24_153012_CardenzaSynth.png
    shot-0001_Launcher.png    (taken while the board's clock was not set)
    .upload-queue             what is still to go up to the community account (a journal)
```

## Rules for a firmware

- **Everything in your folder**, `/sdcard/Apps/<AppName>/`: `Storage::AppDir()`, `Storage::AppPath("Settings/app.cfg")`.
  Make a folder before writing in it with `Storage::EnsureAppDir("Settings")` (it makes `/sdcard/Apps/<AppName>` too).
  Never write at the card's root, in `/sdcard/Launcher/` or in another firmware's folder; reading another
  firmware's files is fine when the user asks for it (a sample, a project), writing them is not.
- **`Settings/` and `Logs/`** are where people (and tools such as `203cli board files`) look for a firmware's
  settings and logs. The other sub-folders above are a recommendation, the names to use for those kinds of files;
  a firmware with files of its own kinds names them as it likes (Cardenza Synth keeps `Projects/` and `Presets/`).
- **Nothing outside it**: the card's root has the Launcher's folder, `Apps/` and `screenshot/`, and nothing new goes
  there without the user's decision. Folders of media that every firmware may read (samples, music) are not decided
  yet: until they are, keep everything in your own folder.
- **The board's settings are not files**: the volume, the screen's brightness, the key lights and the language are
  kept in flash by the HAL, the same in every firmware (`system/settings.h`,
  [SETTINGS.md](SETTINGS.md)). Do not keep copies of them on the card.
- **The folder's name** (`Storage::AppName()`) is `CONFIG_CARDENZA_HAL_APP_NAME` (menuconfig: CardenzaHAL) when it is
  set, else the app description's project name (CMake's `project()`, which `203cli new` sets), made a safe FAT
  folder name: ASCII letters, digits, `-`, `_` and `.`, any other character `_` (a run of them one), none of `.`,
  `_`, `-` at either end, at most 31 characters, a name Windows reserves (`CON`, `NUL`, `COM1`, ...) with a `_`
  after it; `App` when nothing is left. Choose it once: renaming it later means moving your users' files
  (below).
- **No card is normal**: run without one (`Storage::IsMounted()` false); never wait for a card, format one or
  restart because of it.
- **The power goes whenever the user pulls it**: write through the HAL's file library, `storage/files.h` (below),
  which never leaves a file half written.

The template (`examples/template`, what `203cli new` copies) does all of this: it counts its starts in
`Settings/app.cfg` (`Storage::AppSettings()`) and logs a line a start to `Logs/log.txt` (`Files::Appender`,
`Files::Rotate`).

## Names

- **Folders** the HAL and its library make are ASCII in PascalCase (`Settings`, `Saves`), `[A-Za-z0-9._-]`, at
  most 31 characters (the folder's name rule above). `screenshot/` is the one in lower case (the user's decision).
- **Files a firmware makes**: printable ASCII without `\ / : * ? " < > |`, no space or `.` at either end (so no name
  that starts with `.`), not a name Windows reserves (`CON`, `NUL`, `COM1`, ... before the first `.`), at most 64
  characters, a whole path under 200, extensions in lower case. `Files::IsValidName` checks a name.
- **The library's own names**: `<f>.tmp` (a write not finished, never read), `<f>.bak` (the version before, read only
  when `<f>` is missing), `<f>.lost1` ... `.lost9` (a name a cut rename may have left on a file's clusters, kept for a
  disk check) and names that start with `.`. Never name a file of yours so; `Files::List` leaves them out unless asked.
- **Case**: FAT ignores it (`Song.txt` and `SONG.TXT` are one file). Compare names without case before you make one,
  never make two that differ only in case, and show the user's own spelling.
- **Names a user made** on a computer may break these rules and are still read: list what the card gives
  (`Files::List`). A name with a character FAT's code page cannot show comes back with a `?`
  (`Entry::unreadableName`): show it, and ask the user to rename it on a computer, since it cannot be opened by
  that name.
- **Numbered series** (takes, screenshots, slots): `<prefix>-0001.<ext>`, the number padded, so the card's order and
  a computer's agree. Order by the number, not by the file's time.

## Rules for files

The library (`storage/files.h`, `storage/settings_file.h`, `storage/save_slots.h`) follows these rules; code that
goes around it follows them itself.

1. **Replace a file whole, never rewrite it in place** (`Files::WriteAtomic`, `Files::AtomicWriter` for a file made
   in pieces): the new contents go to `<f>.tmp`, which is synced and closed; a stale `<f>.bak` is removed; `<f>`
   becomes `<f>.bak`; `<f>.tmp` becomes `<f>`; `<f>.bak` is removed (`WriteOptions::keepPrevious` keeps it). The
   readers (`Files::ReadAtomic`, `Files::OpenForReading`) take `<f>`, else `<f>.bak`, never `<f>.tmp`: the power going
   at any step leaves one of them whole. This is Cardenza Synth's scheme and names, byte for byte.
2. **Append** logs, recordings and data series (`Files::Appender`): blocks of 2 KB from internal RAM, synced at least
   every second while it is written; readers tolerate a short last record (lines that end in `\n`, or records with a
   length and a check). `Files::Rotate` turns `log.txt` over 64 KB (or what you choose) into `log.1.txt`.
3. **Check every step**: every call returns an `Error` (`Describe` gives `CARD FULL`, `NO SD CARD`, ... for the
   screen). Never retry in a tight loop: the settings' write-behind tries again 5 s after a failure.
4. **Never read a `.tmp`**: it may be cut anywhere. (The template before 2026-12 removed `<f>` and then renamed
   `<f>.tmp`, so a cut in between left a whole `<f>.tmp` alone, which it read; the library reads such a file as
   missing. Reading a lone `.tmp` of a tolerant text format in that one case is not done yet.)
5. **Never free a file's clusters twice.** FAT writes a rename's new name before it clears the old one: cut in
   between, both names show the same clusters, and removing one frees what the other still uses. Before the library
   removes a stale `<f>.tmp` or `<f>.bak`, it checks that the name does not share the file (on the card: the same size
   and time; on a computer: the same inode); if it may, the name becomes `<f>.lost1` instead, the library never
   removes it, and the log asks for a disk check (`CardenzaStorage: ... kept as data.txt.lost1, not removed; check
   the card on a computer`). This costs nothing unless a stale name is there. (Comparing the two names' first clusters through
   FatFs is the exact check; the HAL does not do it yet.)
6. **Never rename or remove a file someone has open.** The board's defaults set FAT's open-file lock
   (`CONFIG_FATFS_FS_LOCK=12`), so FAT refuses it (`Busy`) instead of freeing clusters a reader still uses. Between two
   reads a file is not open: hold it with a `Files::FileGuard` (a sample streamed in blocks, a file shown to the
   user), and the library's writes, renames and removals of it are `Busy`.
7. **Few files open**: the card has 5 for the whole firmware, the HAL's screenshots, `203cli board files` and the
   sample library included. Open, do the work, close. An `AtomicWriter` or an `Appender` keeps one file open while it
   is open; every other call opens at most one and closes it before it returns, and walks folders one at a time
   (`Files::HoldsFile`).
8. **No card on the audio task or in an interrupt**, and nothing longer than a small file (settings, a save) on the
   UI's task. The card's task (`storage/io_queue.h`: `Io::Post`, `Io::Run`) is below the UI; the settings are written
   there.
9. **No card is normal** (`NoCard`): never wait for a card, format one or restart because of it.
10. **Room before a large write**: give `WriteOptions::reserveBytes` (a recording, an export) and a card known to have
    less than that plus a margin (1 MB or 1% of the card, the larger) is `Full` before anything is written.
    `Storage::FreeBytes()` is the free space, counted on the card's task and kept current by the library's writes. A
    card that fills during a write is `Full` and what was written stays (`Appender`), or nothing changed (a replaced
    file).
11. **After a failure the library asks the card** (`Storage::CheckAfterIoError`): an answering card stays mounted
    (`Io`, `Full`), one that does not is retired (`CardLost`; `Storage::IsMounted()` false until `Storage::Init()`
    finds one again). `Files::LastFailure()` is the last failure, for a status line.
12. **Folders under about 1000 entries**: FAT looks names up one by one, and a long name takes several entries. Split
    a long series into folders (`Data/2026-12/`). `Files::List` gives the first 256 unless asked for more.
13. **One writer a file**: while the library writes, renames or removes a file (or a `FileGuard` holds it), another
    call on that name is `Busy` at once; nothing waits. While the card is lent to a computer every call is `Lent`
    and touches nothing.

```cpp
namespace Files = CardenzaHAL::Storage::Files;
using CardenzaHAL::Storage::Error;

Files::MakeFolders("Data");
Error e = Files::WriteAtomic("Data/scores.txt", text);        // in /sdcard/Apps/<AppName>/
std::string back;
e = Files::ReadAtomic("Data/scores.txt", back, 16 * 1024);    // NotFound, TooLarge, NoCard, ...

Files::WriteOptions options;
options.reserveBytes = 2 * 1024 * 1024;                        // Full now rather than halfway
Files::AtomicWriter out;                                       // a file made in pieces
if (out.Begin("Exports/run.csv", options) == Error::None) {
    out.Write(header.data(), header.size());
    // ... rows ...
    e = out.Commit();                                          // destroyed before Commit: nothing changed
}
```

## Settings

`storage/settings_file.h`: a text file of `key=value` lines, read tolerantly and kept in RAM; a change is written
a second after the last one, on the card's task, so a key press that changes a setting costs nothing and the power
going loses at most that second.

```cpp
auto& settings = CardenzaHAL::Storage::AppSettings();          // Settings/app.cfg in your folder
int starts = settings.GetInt("starts", 0) + 1;
settings.SetInt("starts", starts);
```

- The format is Cardenza Synth's: `#` comment lines, keys of `a-z 0-9 _ .` up to 48 characters, values of printable
  ASCII up to 200; at most 256 keys and 16 KB. Unknown keys are kept and written back.
- The file is the user's too (a computer, another device): a write reads the card's file again and applies only this
  device's edits, so keys changed elsewhere survive; when that read fails nothing is written and the edits wait.
  A file over 16 KB is neither read nor replaced (the edits stay in RAM; the log says so once).
- More files: `SettingsFile game("Settings/game.cfg")`, then `Storage::Register(game)` for the write a second later.
- Before the board leaves (power-off, restart, back to the Launcher: `SystemMenu::SetLeaveHook`), call
  `Storage::FlushAll()`. When the card comes back (lent to a computer and given back), call
  `Storage::RefreshAllFromCard()`: the person may have changed the files.
- Without a card the getters give their fallbacks and the edits wait in RAM.

## Save slots

`storage/save_slots.h`, for games and tools: numbered slots, each two copies (`Saves/slot-1.a.sav`, `slot-1.b.sav`).
A save overwrites the older copy in place, so the power going during a save damages only the copy being written; a
load takes the newest copy whose checks pass (a 64-byte header with a sequence number, the payload's size and
CRC-32, a title, and its own CRC-32). No renames: a slot's files keep their names.

```cpp
CardenzaHAL::Storage::SaveSlots saves("slot", 3, kSaveFormat);   // kSaveFormat: your data's version
saves.Save(0, &game, sizeof(game), "LEVEL 4");
uint32_t size = 0, format = 0;
if (saves.Load(0, &game, sizeof(game), &size, &format) == Error::None && format == kSaveFormat) { /* ... */ }
```

`List` reads the headers for a list of slots (title, size, sequence) without the payloads; `Erase` removes both
copies, the older first. A slot with no copy that checks is `BadData`; one that does not fit the buffer is
`TooLarge` (never an older save in its place).

## The card coming and going

What the HAL does today:

- **No card-detect.** `CardenzaHAL::Init` mounts the card once (`Storage::Init`); `Storage::IsMounted()` says
  whether it did. Without a card every library call on a card path is `NoCard` and touches nothing.
- **A card that stops answering** is noticed when an operation fails: the library calls
  `Storage::CheckAfterIoError()`, which retires it (`CardLost`). Mount one again with `Storage::Init()` when your
  firmware wants to (a menu item, the next start); the HAL never probes the card by itself.
- **Lent to a computer** (`USB::Drive::Share`, below): every call is `Lent`, the free space is unknown, and when the
  card is back the firmware calls `Storage::RefreshAllFromCard()`.
- **Settings without a card** stay in RAM and are written when a card answers again (tried every 5 s, no card
  operation while none is mounted).

Choosing whether a run without a card at the start stays without one (Cardenza Synth's rule), probing for a card
on demand, and events for a card mounted, lost, lent and given back are not in the HAL yet.

## Moving old files

A firmware that kept its files elsewhere before (its own folder at the card's root, as Cardenza Synth's
`/sdcard/CardenzaSynth/` until 2026-11) moves them once, at the start, before anything reads them:

```cpp
CardenzaHAL::Init();
CardenzaHAL::Storage::MigrateAppDir("/sdcard/MyFirmware");  // then read Settings/... from AppDir()
```

What it does (`storage/app_dir_logic.h`, tested on a fake card that loses power before each step):

| On the card | What happens |
| --- | --- |
| no old folder | nothing (one `stat`): keep the call for as long as old cards may come |
| only the old folder | one rename to `/sdcard/Apps/<AppName>` (`/sdcard/Apps` made first): nothing is copied, it takes milliseconds whatever is in it |
| both folders | merged: each entry the new folder lacks is renamed into it; a folder both have is merged the same way; an entry both have stays in the old folder, never overwritten and never deleted; a folder that ends up empty is removed |
| a file where the new folder goes, or the card refuses a step | it stops there (what moved stays moved) and tries again at the next start |

- **A power cut at any moment loses nothing.** Every step is one rename, one folder made or one empty folder
  removed, so each file is in the old place or the new one; the next start runs the same steps and finishes.
  (FAT's rename writes the new name before it clears the old one: cut between the two, both names show the
  same files, which the next start leaves alone; a computer's disk check tidies that up.)
- **One log line** (tag `CardenzaStorage`) when something moved or was left: `moved /sdcard/MyFirmware to
  /sdcard/Apps/MyFirmware`, or `merged ...: 3 moved, 2 left in the old folder (already there: Settings/app.cfg,
  ...)`. What was left stays in the old folder until the user removes it (or, once the new folder lacks it,
  the next start moves it in).
- It needs a mounted card and takes the card for its own: call it before anything else uses files.

### Going back to an older version

A user may install an older version of the firmware after the move. That version still looks in its old
folder: it finds it gone (or holding only what the merge left), starts as on a new card (its default settings,
none of the user's files) and makes the old folder again for what it saves. Nothing in `/sdcard/Apps/` is
touched by it. When the user installs the newer version again, the merge brings across what the older one
saved there that the new folder lacks; what both have (its settings file, say, or a working file it rewrote)
stays in the old folder: copy it over by hand to keep that version of it. Say this in your release notes when
you move.

## The screenshots' folder

`/sdcard/screenshot/` holds the screenshots of every firmware and of the Launcher ([SCREENSHOTS.md](SCREENSHOTS.md)):
`<date>_<time>_<firmware>.png` (UTC) or `shot-NNNN_<firmware>.png`, each written to a temporary `.<name>.tmp` and
renamed, and `.upload-queue`, the journal of what is still to be uploaded (`Q`, `U`, `S` lines). The HAL and the
Launcher write there; a firmware's own code does not (`Screenshot::Take()` to take one). It is the user's: delete
what you like from a computer; a shot deleted before it went up is skipped.

## The Launcher's folder

`/sdcard/Launcher/` is the 203 Launcher's (the firmware it downloads, its settings file, backups of
partitions, the font pack). A firmware reads nothing there and writes nothing there; the Launcher moved its
own files there from the card's root itself (203-launcher).

## From a computer

`203cli board files` reads and writes the card of a Cardenza on USB while a firmware on CardenzaHAL runs
(`docs/usb-dev.md`): `203cli board files ls Apps/<AppName>`, `203cli board files get Apps/<AppName>/Logs/log.txt`.
A card in a computer's reader shows the same folders.

The web build (`tools/cardenza_web.py`) has a card at `/sdcard` too, kept in the browser: the same paths work.

### Lent to the computer as a USB drive

A firmware built with `CONFIG_CARDENZA_HAL_USB_DRIVE` can lend the card to the computer (`USB::Drive::Share`,
[`usb/drive.h`](https://github.com/203-Systems/CardenzaHAL/blob/main/usb/drive.h)): the computer then sees the whole
card, every firmware's folder and the Launcher's included, and the firmware sees none of it until the card comes
back. While it is lent `Storage::LentToComputer()` is true and every file operation under `/sdcard` fails: keep
nothing open on the card when you share (the listener's `State::Starting` is the moment to close it), and read your
settings again when the card is back (`State::Off`), since the person may have changed them. Treat what you find
then like a card that was in a computer's reader: files may be new, changed or gone, and a cable pulled mid-copy
can leave a file cut. Write your files through the library (`storage/files.h`) and they survive it.

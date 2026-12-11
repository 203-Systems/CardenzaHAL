#pragma once

// A firmware's settings on the SD card (docs/SD-CARD.md, "Settings"): a text file of `key=value` lines, read
// tolerantly, kept in RAM, and written a second after the last change on the card's task, so a setting changed by a
// key press costs the key press nothing and the power going at any moment loses at most that second.
//
//   auto& settings = CardenzaHAL::Storage::AppSettings();      // Settings/app.cfg in the firmware's folder
//   int starts = settings.GetInt("starts", 0) + 1;
//   settings.SetInt("starts", starts);                         // on the card a second later
//
// The format (CardenzaSynth's, so its files and these are one format):
// - one `key=value` a line; `#` starts a comment line; blank lines and lines that are not key=value are skipped.
// - keys: 1-48 characters of a-z 0-9 _ . (not starting with _ or .); values: printable ASCII, at most 200 characters,
//   spaces around the key and the value are trimmed.
// - unknown keys are kept and written back; a key written twice keeps its first place and its last value.
// - at most 16 KB and 256 keys: a file over 16 KB is not settings this code wrote, and is neither read nor replaced
//   (the changes stay in RAM, logged once); it is not a card failure.
//
// The file can change behind the firmware (the user edits it on a computer, another card goes in): the store is a
// cache plus this device's edits. A write reads the card's file again and applies only the edits, so the keys it did
// not change keep what the card has; when that read fails nothing is written and the edits wait.
//
// Thread-safe: getters and setters from any task (not the audio task or an interrupt: a first use reads the card).

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "storage/files.h"

namespace CardenzaHAL::Storage {

    namespace SettingsText {
        using Entry = std::pair<std::string, std::string>;

        inline constexpr std::size_t kMaxKey = 48;
        inline constexpr std::size_t kMaxValue = 200;
        inline constexpr std::size_t kMaxFileBytes = 16 * 1024;
        inline constexpr std::size_t kMaxEntries = 256;

        bool IsValidKey(std::string_view key);
        bool IsValidValue(std::string_view value);
        // The entries in file order; `rejectedLines` counts the lines skipped (not key=value, a bad key or value, a
        // key past kMaxEntries).
        std::vector<Entry> Parse(std::string_view text, std::size_t* rejectedLines = nullptr);
        // `header`'s lines as "# " comment lines, then one key=value line an entry.
        std::string Format(const std::vector<Entry>& entries, std::string_view header);
    }  // namespace SettingsText

    class SettingsFile {
    public:
        // Written this long after the last change; after a failed write, tried again this long after it.
        static constexpr uint32_t kWriteDelayMs = 1000;
        static constexpr uint32_t kRetryMs = 5000;
        static constexpr uint32_t kNever = 0xFFFFFFFFu;

        // `path` as storage/files.h takes it ("Settings/game.cfg" is in the firmware's folder). `scope` names the store
        // in the file's first comment line ("Cardenza settings: <scope>"); default: the file's name. Not registered:
        // Register it for the write a second after a change (AppSettings() is).
        explicit SettingsFile(std::string path, std::string scope = {});
        // Unregisters it. Edits not written by then are lost: Flush first.
        ~SettingsFile();
        SettingsFile(const SettingsFile&) = delete;
        SettingsFile& operator=(const SettingsFile&) = delete;

        const std::string& Path() const { return path_; }
        // The comment lines written above the entries (without "# ", lines split at '\n').
        void SetHeader(std::string header);

        // Reads the card's file (<path>, else <path>.bak) and drops the edits not written. Without a card, or a file
        // that cannot be read: an empty store (the getters give their fallbacks). The first getter or setter does it.
        void Load();
        bool Loaded() const;
        // Reads the card's file again and applies the edits not written on top (a card put back, a file changed on a
        // computer). False, and nothing changes, when the file cannot be read (no card, too large, not a file); a
        // missing file is an empty store.
        bool RefreshFromCard();

        bool Has(std::string_view key) const;
        std::string GetString(std::string_view key, std::string_view fallback = {}) const;
        // `fallback` when the key is missing, not a whole number, or outside [minimum, maximum].
        int GetInt(std::string_view key, int fallback, int minimum = -2147483647 - 1, int maximum = 2147483647) const;
        // 1/0, true/false, on/off, yes/no (any case); `fallback` otherwise.
        bool GetBool(std::string_view key, bool fallback) const;
        // A copy of every entry, in file order.
        std::vector<SettingsText::Entry> Entries() const;

        // False, and nothing changes, for a bad key or value, or a new key when the store has 256.
        bool SetString(std::string_view key, std::string_view value);
        bool SetInt(std::string_view key, int value);
        bool SetBool(std::string_view key, bool value);
        // Removes the key here and, at the next write, from the card's file (even one that has it and this store did
        // not know). False only for a bad key.
        bool Remove(std::string_view key);

        // Edits not on the card yet.
        bool Dirty() const;
        // Grows with every change (one seen in the card's file too).
        uint32_t Revision() const;

        // Writes the edits now, on the caller's task: reads the card's file, applies the edits, replaces the file
        // (files.h WriteAtomic, its folder made). None when nothing is left to write; otherwise the edits stay
        // (NoCard, Lent, TooLarge for a card file over 16 KB or more than 16 KB to write, a card error).
        Error Flush();

        // When the store wants writing, `now` (detail::NowMs) given: 0 now, kNever when clean.
        uint32_t WriteWaitMs(uint32_t now) const;
        // The write-behind rule alone: `sinceChangeMs` after the last change, `sinceFailureMs` after the last failed
        // write (`failed`): kWriteDelayMs after the change, and kRetryMs after a failure.
        static uint32_t WriteWait(uint32_t sinceChangeMs, bool failed, uint32_t sinceFailureMs);

    private:
        friend void Register(SettingsFile& store);
        friend void Unregister(SettingsFile& store);

        struct Edit {
            std::string key;
            std::string value;
            bool removed = false;
            uint32_t stamp = 0;  // which change it is: a write takes off only the edits it wrote
        };

        void EnsureLoaded() const;
        void RecordEditLocked(std::string_view key, std::string_view value, bool removed);
        void Changed();
        std::string HeaderLocked() const;

        std::string path_;
        std::string scope_;
        mutable std::mutex mutex_;       // everything below
        std::mutex flushMutex_;          // one write at a time
        std::string header_;
        mutable std::vector<SettingsText::Entry> entries_;
        std::vector<Edit> edits_;
        mutable bool loaded_ = false;
        bool dirty_ = false;
        bool failed_ = false;
        bool tooLargeSaid_ = false;
        bool registered_ = false;
        uint32_t changedAtMs_ = 0;
        uint32_t failedAtMs_ = 0;
        mutable uint32_t revision_ = 0;
        uint32_t stamps_ = 0;
    };

    // This firmware's settings: Settings/app.cfg in its folder (Storage::AppDir()), registered, read at first use.
    SettingsFile& AppSettings();

    // A registered store is written a second after its last change on the card's task (storage/io_queue.h) and by
    // FlushAll. Up to 16; the store must outlive its registration (its destructor unregisters it).
    void Register(SettingsFile& store);
    void Unregister(SettingsFile& store);
    // Writes every registered store now, on the caller's task: before a power-off, a restart or a hand-over to the
    // Launcher (system/menu.h SetLeaveHook). None when nothing is left only in RAM, else the first failure.
    Error FlushAll();
    // RefreshFromCard on every registered store (a card put in again). False when one could not be read.
    bool RefreshAllFromCard();

}  // namespace CardenzaHAL::Storage

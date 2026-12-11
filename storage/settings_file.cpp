// storage/settings_file.h: CardenzaSynth's settings files (OS/Storage/Settings), made thread-safe and written behind
// on the card's task.

#include "storage/settings_file.h"

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <sys/stat.h>

#include "storage/internal/card.h"
#include "storage/io_queue.h"

namespace CardenzaHAL::Storage {

namespace SettingsText {

namespace {

bool IsKeyCharacter(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '.';
}

std::string_view Trim(std::string_view text)
{
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) text.remove_prefix(1);
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) text.remove_suffix(1);
    return text;
}

}  // namespace

bool IsValidKey(std::string_view key)
{
    if (key.empty() || key.size() > kMaxKey || key.front() == '.' || key.front() == '_') return false;
    return std::all_of(key.begin(), key.end(), IsKeyCharacter);
}

bool IsValidValue(std::string_view value)
{
    if (value.size() > kMaxValue) return false;
    if (!value.empty() && (value.front() == ' ' || value.back() == ' ')) return false;
    return std::all_of(value.begin(), value.end(), [](char c) { return c >= 32 && c < 127; });
}

std::vector<Entry> Parse(std::string_view text, std::size_t* rejectedLines)
{
    std::vector<Entry> entries;
    std::size_t rejected = 0;
    while (!text.empty())
    {
        const std::size_t end = text.find('\n');
        std::string_view line = text.substr(0, end);
        text = end == std::string_view::npos ? std::string_view() : text.substr(end + 1);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        line = Trim(line);
        if (line.empty() || line.front() == '#') continue;
        const std::size_t equals = line.find('=');
        if (equals == std::string_view::npos)
        {
            ++rejected;
            continue;
        }
        const std::string_view key = Trim(line.substr(0, equals));
        const std::string_view value = Trim(line.substr(equals + 1));
        if (!IsValidKey(key) || !IsValidValue(value))
        {
            ++rejected;
            continue;
        }
        const auto existing = std::find_if(entries.begin(), entries.end(), [&](const Entry& entry) { return entry.first == key; });
        if (existing != entries.end()) existing->second = std::string(value);
        else if (entries.size() < kMaxEntries) entries.emplace_back(std::string(key), std::string(value));
        else ++rejected;
    }
    if (rejectedLines != nullptr) *rejectedLines = rejected;
    return entries;
}

std::string Format(const std::vector<Entry>& entries, std::string_view header)
{
    std::string text;
    while (!header.empty())
    {
        const std::size_t end = header.find('\n');
        text.append("# ");
        text.append(header.substr(0, end));
        text.push_back('\n');
        header = end == std::string_view::npos ? std::string_view() : header.substr(end + 1);
    }
    for (const auto& entry : entries)
    {
        text.append(entry.first);
        text.push_back('=');
        text.append(entry.second);
        text.push_back('\n');
    }
    return text;
}

}  // namespace SettingsText

namespace {

using SettingsText::Entry;

constexpr std::size_t kMaxStores = 16;

bool EqualsIgnoreCase(std::string_view text, std::string_view lower)
{
    if (text.size() != lower.size()) return false;
    for (std::size_t index = 0; index < text.size(); ++index)
    {
        char c = text[index];
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        if (c != lower[index]) return false;
    }
    return true;
}

bool OnCard(const std::string& path)
{
    const std::string root = detail::CardRoot();
    return !root.empty() && path.compare(0, root.size(), root) == 0 && (path.size() == root.size() || path[root.size()] == '/');
}

enum class FileState { Missing, Regular, TooLarge, Error };

FileState Inspect(const std::string& path)
{
    struct stat info {};
    if (detail::Ops().stat(path.c_str(), &info) != 0)
    {
        // Only ENOENT is a missing file: EIO, EACCES or ENOTDIR must never make an unreadable card or a path in the
        // way look like an empty settings file.
        return errno == ENOENT ? FileState::Missing : FileState::Error;
    }
    if (!S_ISREG(info.st_mode) || info.st_size < 0) return FileState::Error;
    // Past the limit it is not a file this code wrote: neither read nor replaced, and no sign of a card gone.
    if (static_cast<unsigned long long>(info.st_size) > SettingsText::kMaxFileBytes) return FileState::TooLarge;
    return FileState::Regular;
}

// The card's entries of `path` (its .bak when the file is missing): None (a missing file is no entries), or why not.
Error ReadCard(const std::string& relative, std::vector<Entry>& entries)
{
    const std::string path = Files::Resolve(relative);
    if (OnCard(path))
    {
        const Error access = detail::CardAccess();
        if (access != Error::None) return access;
    }
    std::string source = path;
    FileState state = Inspect(source);
    if (state == FileState::Missing)
    {
        source += ".bak";
        state = Inspect(source);
    }
    if (state == FileState::TooLarge) return Error::TooLarge;
    if (state == FileState::Error)
    {
        if (OnCard(path) && !detail::CardAnswers()) return Error::CardLost;
        return Error::Io;
    }
    if (state == FileState::Missing)
    {
        entries.clear();
        return Error::None;
    }
    std::string text;
    const Error error = Files::ReadAtomic(source, text, SettingsText::kMaxFileBytes);
    if (error != Error::None) return error;
    entries = SettingsText::Parse(text);
    return Error::None;
}

std::string ParentOf(const std::string& path)
{
    const std::size_t slash = path.find_last_of('/');
    return slash == std::string::npos ? std::string() : path.substr(0, slash);
}

std::string NameOf(const std::string& path)
{
    const std::size_t slash = path.find_last_of('/');
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

template <typename List>
auto FindKey(List& list, std::string_view key)
{
    return std::find_if(list.begin(), list.end(), [&](const auto& item) { return item.first == key; });
}

// The edits on top of `entries`, in their order (CardenzaSynth's ApplyEdits).
template <typename Edits>
void ApplyEdits(std::vector<Entry>& entries, const Edits& edits)
{
    for (const auto& edit : edits)
    {
        const auto entry = FindKey(entries, edit.key);
        if (edit.removed)
        {
            if (entry != entries.end()) entries.erase(entry);
        }
        else if (entry != entries.end()) entry->second = edit.value;
        else entries.emplace_back(edit.key, edit.value);
    }
}

// ---- The registry and the write behind ------------------------------------------------------------------------------

std::mutex g_registryMutex;  // the list, and a store being written behind (Unregister waits for it)
SettingsFile* g_stores[kMaxStores] = {};

void WriteBehind()
{
    std::lock_guard<std::mutex> lock(g_registryMutex);
    uint32_t next = SettingsFile::kNever;
    for (SettingsFile* store : g_stores)
    {
        if (store == nullptr) continue;
        uint32_t wait = store->WriteWaitMs(detail::NowMs());
        if (wait == 0)
        {
            (void)store->Flush();
            wait = store->WriteWaitMs(detail::NowMs());
        }
        next = std::min(next, wait);
    }
    if (next != SettingsFile::kNever) Io::WakeIn(next);
}

}  // namespace

// ---- SettingsFile -------------------------------------------------------------------------------------------------------

SettingsFile::SettingsFile(std::string path, std::string scope) : path_(std::move(path)), scope_(std::move(scope)) {}

SettingsFile::~SettingsFile()
{
    Unregister(*this);
}

void SettingsFile::SetHeader(std::string header)
{
    std::lock_guard<std::mutex> lock(mutex_);
    header_ = std::move(header);
}

std::string SettingsFile::HeaderLocked() const
{
    if (!header_.empty()) return header_;
    return "Cardenza settings: " + (scope_.empty() ? NameOf(path_) : scope_) + "\nkey=value per line; unknown keys are kept";
}

void SettingsFile::Load()
{
    std::vector<Entry> entries;
    (void)ReadCard(path_, entries);
    std::lock_guard<std::mutex> lock(mutex_);
    entries_ = std::move(entries);
    edits_.clear();
    dirty_ = false;
    loaded_ = true;
    ++revision_;
}

void SettingsFile::EnsureLoaded() const
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (loaded_) return;
    }
    // The card is read without the lock (another task may read it at the same time: the first to finish fills it).
    std::vector<Entry> entries;
    (void)ReadCard(path_, entries);
    std::lock_guard<std::mutex> lock(mutex_);
    if (loaded_) return;
    entries_ = std::move(entries);
    loaded_ = true;
}

bool SettingsFile::Loaded() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return loaded_;
}

bool SettingsFile::RefreshFromCard()
{
    std::vector<Entry> refreshed;
    if (ReadCard(path_, refreshed) != Error::None) return false;
    std::lock_guard<std::mutex> lock(mutex_);
    ApplyEdits(refreshed, edits_);
    if (entries_ != refreshed) ++revision_;
    entries_ = std::move(refreshed);
    loaded_ = true;
    return true;
}

bool SettingsFile::Has(std::string_view key) const
{
    EnsureLoaded();
    std::lock_guard<std::mutex> lock(mutex_);
    return FindKey(entries_, key) != entries_.end();
}

std::string SettingsFile::GetString(std::string_view key, std::string_view fallback) const
{
    EnsureLoaded();
    std::lock_guard<std::mutex> lock(mutex_);
    const auto entry = FindKey(entries_, key);
    return entry != entries_.end() ? entry->second : std::string(fallback);
}

int SettingsFile::GetInt(std::string_view key, int fallback, int minimum, int maximum) const
{
    if (!Has(key)) return fallback;
    const std::string text = GetString(key);
    if (text.empty()) return fallback;
    char* end = nullptr;
    errno = 0;
    const long value = std::strtol(text.c_str(), &end, 10);
    if (errno != 0 || end == text.c_str() || *end != '\0' || value < minimum || value > maximum) return fallback;
    return static_cast<int>(value);
}

bool SettingsFile::GetBool(std::string_view key, bool fallback) const
{
    if (!Has(key)) return fallback;
    const std::string text = GetString(key);
    if (text == "1" || EqualsIgnoreCase(text, "true") || EqualsIgnoreCase(text, "on") || EqualsIgnoreCase(text, "yes")) return true;
    if (text == "0" || EqualsIgnoreCase(text, "false") || EqualsIgnoreCase(text, "off") || EqualsIgnoreCase(text, "no")) return false;
    return fallback;
}

std::vector<Entry> SettingsFile::Entries() const
{
    EnsureLoaded();
    std::lock_guard<std::mutex> lock(mutex_);
    return entries_;
}

void SettingsFile::RecordEditLocked(std::string_view key, std::string_view value, bool removed)
{
    const uint32_t stamp = ++stamps_;
    const auto edit = std::find_if(edits_.begin(), edits_.end(), [&](const Edit& item) { return item.key == key; });
    if (edit != edits_.end())
    {
        edit->value = std::string(value);
        edit->removed = removed;
        edit->stamp = stamp;
    }
    else
    {
        edits_.push_back({std::string(key), std::string(value), removed, stamp});
    }
    dirty_ = true;
    changedAtMs_ = detail::NowMs();
    ++revision_;
}

void SettingsFile::Changed()
{
    bool registered = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        registered = registered_;
    }
    // The card's task looks at every registered store and sleeps until the first wants writing.
    if (registered) (void)Io::Run(WriteBehind);
}

bool SettingsFile::SetString(std::string_view key, std::string_view value)
{
    if (!SettingsText::IsValidKey(key) || !SettingsText::IsValidValue(value)) return false;
    EnsureLoaded();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto entry = FindKey(entries_, key);
        if (entry != entries_.end() && entry->second == value) return true;
        if (entry == entries_.end() && entries_.size() >= SettingsText::kMaxEntries) return false;
        RecordEditLocked(key, value, false);
        if (entry != entries_.end()) entry->second = std::string(value);
        else entries_.emplace_back(std::string(key), std::string(value));
    }
    Changed();
    return true;
}

bool SettingsFile::SetInt(std::string_view key, int value)
{
    return SetString(key, std::to_string(value));
}

bool SettingsFile::SetBool(std::string_view key, bool value)
{
    return SetString(key, value ? "1" : "0");
}

bool SettingsFile::Remove(std::string_view key)
{
    if (!SettingsText::IsValidKey(key)) return false;
    EnsureLoaded();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto entry = FindKey(entries_, key);
        const auto edit = std::find_if(edits_.begin(), edits_.end(), [&](const Edit& item) { return item.key == key; });
        if (entry == entries_.end() && edit != edits_.end() && edit->removed) return true;
        RecordEditLocked(key, {}, true);
        if (entry != entries_.end()) entries_.erase(entry);
    }
    Changed();
    return true;
}

bool SettingsFile::Dirty() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return dirty_;
}

uint32_t SettingsFile::Revision() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return revision_;
}

Error SettingsFile::Flush()
{
    std::lock_guard<std::mutex> writing(flushMutex_);
    std::vector<Edit> edits;
    std::string header;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!dirty_) return Error::None;
        edits = edits_;
        header = HeaderLocked();
    }
    // The card's file as it is now, this device's edits on top: keys changed elsewhere keep what the card has.
    std::vector<Entry> merged;
    Error error = ReadCard(path_, merged);
    std::string text;
    if (error == Error::None)
    {
        ApplyEdits(merged, edits);
        text = SettingsText::Format(merged, header);
        if (text.size() > SettingsText::kMaxFileBytes) error = Error::TooLarge;
    }
    if (error == Error::None) error = Files::MakeFolders(ParentOf(Files::Resolve(path_)));
    if (error == Error::None) error = Files::WriteAtomic(path_, text);
    std::lock_guard<std::mutex> lock(mutex_);
    if (error != Error::None)
    {
        failed_ = true;
        failedAtMs_ = detail::NowMs();
        if (error == Error::TooLarge && !tooLargeSaid_)
        {
            const std::string line = Files::Resolve(path_) + ": over 16 KB of settings, not replaced; changes kept in RAM";
            detail::Warn(line.c_str());
            tooLargeSaid_ = true;
        }
        return error;
    }
    failed_ = false;
    // Off go the edits written; one made meanwhile stays (a newer stamp) and goes on top of what was written.
    edits_.erase(std::remove_if(edits_.begin(), edits_.end(),
                                [&](const Edit& edit) {
                                    return std::any_of(edits.begin(), edits.end(), [&](const Edit& written) {
                                        return written.key == edit.key && written.stamp == edit.stamp;
                                    });
                                }),
                 edits_.end());
    ApplyEdits(merged, edits_);
    if (entries_ != merged) ++revision_;
    entries_ = std::move(merged);
    loaded_ = true;
    dirty_ = !edits_.empty();
    return Error::None;
}

uint32_t SettingsFile::WriteWait(uint32_t sinceChangeMs, bool failed, uint32_t sinceFailureMs)
{
    uint32_t wait = sinceChangeMs >= kWriteDelayMs ? 0 : kWriteDelayMs - sinceChangeMs;
    if (failed && sinceFailureMs < kRetryMs) wait = std::max(wait, kRetryMs - sinceFailureMs);
    return wait;
}

uint32_t SettingsFile::WriteWaitMs(uint32_t now) const
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (!dirty_) return kNever;
    return WriteWait(now - changedAtMs_, failed_, now - failedAtMs_);
}

// ---- The registry ---------------------------------------------------------------------------------------------------------

SettingsFile& AppSettings()
{
    static SettingsFile* store = [] {
        const std::string folder = detail::AppFolder();
        auto* made = new SettingsFile("Settings/app.cfg", NameOf(folder));
        Register(*made);
        return made;
    }();
    return *store;
}

void Register(SettingsFile& store)
{
    bool dirty = false;
    {
        std::lock_guard<std::mutex> lock(g_registryMutex);
        SettingsFile** free = nullptr;
        for (SettingsFile*& slot : g_stores)
        {
            if (slot == &store) return;
            if (slot == nullptr && free == nullptr) free = &slot;
        }
        if (free == nullptr)
        {
            detail::Warn("settings: more than 16 registered stores, one is written only by its own Flush");
            return;
        }
        *free = &store;
        std::lock_guard<std::mutex> state(store.mutex_);
        store.registered_ = true;
        dirty = store.dirty_;
    }
    if (dirty) (void)Io::Run(WriteBehind);
}

void Unregister(SettingsFile& store)
{
    // Waits for a write behind that has the store (it holds the registry's lock while it writes).
    std::lock_guard<std::mutex> lock(g_registryMutex);
    for (SettingsFile*& slot : g_stores)
        if (slot == &store) slot = nullptr;
    std::lock_guard<std::mutex> state(store.mutex_);
    store.registered_ = false;
}

Error FlushAll()
{
    std::lock_guard<std::mutex> lock(g_registryMutex);
    Error first = Error::None;
    for (SettingsFile* store : g_stores)
    {
        if (store == nullptr) continue;
        const Error error = store->Flush();
        if (first == Error::None) first = error;
    }
    return first;
}

bool RefreshAllFromCard()
{
    std::lock_guard<std::mutex> lock(g_registryMutex);
    bool refreshed = true;
    for (SettingsFile* store : g_stores)
        if (store != nullptr) refreshed = store->RefreshFromCard() && refreshed;
    return refreshed;
}

}  // namespace CardenzaHAL::Storage

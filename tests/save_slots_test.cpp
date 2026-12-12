// storage/save_slots.h: the copy format byte for byte, the copies taking turns, a damaged copy (its header, its payload,
// cut short, a wrong CRC) passed over for the other, the power going before each step of a save and of an erase, and
// slots without a card.
#include <cassert>
#include <cstring>
#include <string>

#include "storage/save_slots.h"
#include "storage_card_fixture.h"

using namespace CardenzaHAL::Storage;
using namespace StorageTest;

namespace {

uint32_t Le32(const std::string& bytes, std::size_t at)
{
    uint32_t value = 0;
    for (int i = 3; i >= 0; --i) value = (value << 8) | static_cast<uint8_t>(bytes[at + i]);
    return value;
}

std::string LoadText(const SaveSlots& slots, uint8_t slot, Error* error = nullptr)
{
    char buffer[256] = {};
    uint32_t size = 0;
    const Error result = slots.Load(slot, buffer, sizeof(buffer), &size);
    if (error != nullptr) *error = result;
    return result == Error::None ? std::string(buffer, size) : std::string("<") + Describe(result) + ">";
}

void Format()
{
    assert(Crc32("123456789", 9) == 0xCBF43926u);
    assert(Crc32("", 0) == 0);
    assert(Crc32("6789", 4, Crc32("12345", 5)) == 0xCBF43926u);  // in pieces

    FreshCard("slots-format");
    SaveSlots slots("slot", 3, 7);
    assert(slots.CopyPath(0, 0) == App("Saves/slot-1.a.sav") && slots.CopyPath(2, 1) == App("Saves/slot-3.b.sav"));
    assert(slots.Save(0, "PAYLOAD", 7, "LEVEL 4") == Error::None);
    const std::string copy = Contents(App("Saves/slot-1.a.sav"));
    assert(copy.size() == 64 + 7 && !Exists(App("Saves/slot-1.b.sav")));
    assert(copy.compare(0, 4, "CZSV") == 0);
    assert(static_cast<uint8_t>(copy[4]) == 1 && copy[5] == 0 && static_cast<uint8_t>(copy[6]) == 64 && copy[7] == 0);
    assert(Le32(copy, 8) == 7 && Le32(copy, 12) == 1 && Le32(copy, 16) == 7 && Le32(copy, 20) == Crc32("PAYLOAD", 7));
    assert(copy.compare(24, 8, std::string("LEVEL 4\0", 8)) == 0 && copy.substr(31, 25) == std::string(25, '\0'));
    assert(Le32(copy, 60) == 0 && copy.substr(64) == "PAYLOAD");
    std::string zeroed = copy.substr(0, 64);
    zeroed.replace(56, 4, std::string(4, '\0'));
    assert(Le32(copy, 56) == Crc32(zeroed.data(), 64));
    // A title past 31 characters is cut; it is NUL-terminated.
    assert(slots.Save(1, "", 0, std::string(40, 'T')) == Error::None);
    SlotInfo info[3];
    assert(slots.List(info, 3) == Error::None);
    assert(info[0].used && info[0].sequence == 1 && info[0].bytes == 7 && info[0].appFormat == 7 && std::string(info[0].title) == "LEVEL 4");
    assert(info[1].used && info[1].bytes == 0 && std::string(info[1].title) == std::string(31, 'T'));
    assert(!info[2].used && info[2].slot == 2);
    assert(LoadText(slots, 1).empty());
}

void Turns()
{
    FreshCard("slots-turns");
    SaveSlots slots("game", 2, 3);
    Error error = Error::None;
    assert(LoadText(slots, 0, &error) == "<NOT FOUND>" && error == Error::NotFound);
    assert(slots.Save(0, "one", 3) == Error::None);
    assert(slots.Save(0, "two", 3) == Error::None);
    assert(Contents(slots.CopyPath(0, 0)).substr(64) == "one" && Contents(slots.CopyPath(0, 1)).substr(64) == "two");
    assert(slots.Save(0, "three", 5) == Error::None);  // over the older copy, a
    assert(Contents(slots.CopyPath(0, 0)).substr(64) == "three" && LoadText(slots, 0) == "three");
    uint32_t size = 0, format = 0;
    char small[4];
    assert(slots.Load(0, small, sizeof(small), &size, &format) == Error::TooLarge);
    char buffer[8];
    assert(slots.Load(0, buffer, sizeof(buffer), &size, &format) == Error::None && size == 5 && format == 3);
    SlotInfo info;
    assert(slots.List(&info, 1) == Error::None && info.sequence == 3);
    assert(slots.Save(2, "x", 1) == Error::BadName && slots.Load(2, buffer, 8) == Error::BadName);
    // Only the slot's own names in the folder: no .tmp, no .bak, nothing renamed.
    assert(Names(App("Saves")) == "game-1.a.sav game-1.b.sav");
    assert(slots.Erase(0) == Error::None && LoadText(slots, 0) == "<NOT FOUND>" && Names(App("Saves")).empty());
    assert(slots.Erase(1) == Error::None);
}

void Damage()
{
    FreshCard("slots-damage");
    SaveSlots slots;
    assert(slots.Save(0, "older", 5) == Error::None && slots.Save(0, "newer", 5) == Error::None);
    const std::string a = Contents(slots.CopyPath(0, 0));
    const std::string b = Contents(slots.CopyPath(0, 1));

    // The payload damaged: the other copy.
    std::string bad = b;
    bad[64] ^= 1;
    Put(slots.CopyPath(0, 1), bad);
    assert(LoadText(slots, 0) == "older");
    // The header's check wrong.
    bad = b;
    bad[56] ^= 0x80;
    Put(slots.CopyPath(0, 1), bad);
    assert(LoadText(slots, 0) == "older");
    // A field changed under a right-looking header: its CRC does not match.
    bad = b;
    bad[12] = 9;
    Put(slots.CopyPath(0, 1), bad);
    assert(LoadText(slots, 0) == "older");
    // Cut short (inside the payload, inside the header), empty, another file's magic.
    for (const std::string& cut : {b.substr(0, 66), b.substr(0, 30), std::string(), "RIFF" + b.substr(4)})
    {
        Put(slots.CopyPath(0, 1), cut);
        assert(LoadText(slots, 0) == "older");
    }
    // A save goes over the damaged copy, not the good older one.
    assert(slots.Save(0, "newest", 6) == Error::None);
    assert(Contents(slots.CopyPath(0, 0)) == a && LoadText(slots, 0) == "newest");
    SlotInfo info;
    assert(slots.List(&info, 1) == Error::None && info.sequence == 2);  // the older one was 1

    // Both damaged: BadData; a header that checks but a payload that does not: BadData too.
    bad = a;
    bad[64] ^= 1;
    Put(slots.CopyPath(0, 0), bad);
    Put(slots.CopyPath(0, 1), "junk");
    Error error = Error::None;
    assert(LoadText(slots, 0, &error) == "<DAMAGED FILE>" && error == Error::BadData);
    // ... and the next save still works and is read.
    assert(slots.Save(0, "fresh", 5) == Error::None && LoadText(slots, 0) == "fresh");
}

void PowerCuts()
{
    // A save: open, write the header, write the payload, fsync, close.
    FreshCard("slots-cuts");
    SaveSlots slots;
    assert(slots.Save(0, "first", 5) == Error::None && slots.Save(0, "second", 6) == Error::None);
    int before = HostCard::Operations();
    assert(slots.Save(0, "third", 5) == Error::None);
    const int steps = HostCard::Operations() - before;
    assert(steps == 5);
    for (int cut = 0; cut <= steps; ++cut)
    {
        FreshCard("slots-cuts");
        assert(slots.Save(0, "first", 5) == Error::None && slots.Save(0, "second", 6) == Error::None);
        HostCard::CutPowerAfter(cut);
        const Error error = slots.Save(0, "third", 5);
        HostCard::RestorePower();
        HostCard::SetPresent(true);
        const std::string text = LoadText(slots, 0);
        // The copy being written is the older one: the last save is always there.
        assert(text == "second" || text == "third");
        if (cut == steps) assert(error == Error::None && text == "third");
        // The next save works.
        assert(slots.Save(0, "fourth", 6) == Error::None && LoadText(slots, 0) == "fourth");
    }
    // An erase: the older copy goes first.
    for (int cut = 0; cut <= 2; ++cut)
    {
        FreshCard("slots-erase");
        assert(slots.Save(0, "first", 5) == Error::None && slots.Save(0, "second", 6) == Error::None);
        HostCard::CutPowerAfter(cut);
        (void)slots.Erase(0);
        HostCard::RestorePower();
        HostCard::SetPresent(true);
        const std::string text = LoadText(slots, 0);
        assert(text == (cut < 2 ? "second" : "<NOT FOUND>"));
    }
}

void NoCard()
{
    FreshCard("slots-no-card");
    SaveSlots slots;
    assert(slots.Save(0, "kept", 4) == Error::None);
    HostCard::SetPresent(false);
    SlotInfo info;
    char buffer[8];
    assert(slots.Save(0, "x", 1) == Error::NoCard && slots.Load(0, buffer, 8) == Error::NoCard);
    assert(slots.List(&info, 1) == Error::NoCard && slots.Erase(0) == Error::NoCard);
    HostCard::SetPresent(true);
    HostCard::SetLent(true);
    assert(slots.Save(0, "x", 1) == Error::Lent && slots.Load(0, buffer, 8) == Error::Lent);
    HostCard::SetLent(false);
    // Full, known before writing.
    HostCard::SetFreeBytes(10);
    assert(slots.Save(0, "much more than ten bytes", 24) == Error::Full && LoadText(slots, 0) == "kept");
    HostCard::SetFreeBytes(-1);
    // A guarded copy (a save another task makes): Busy.
    Files::FileGuard guard(slots.CopyPath(0, 1));
    assert(slots.Save(0, "x", 1) == Error::Busy);
}

}  // namespace

int main(int argc, char** argv)
{
    Begin(argc, argv);
    Format();
    Turns();
    Damage();
    PowerCuts();
    NoCard();
    std::puts("save slots: all passed");
    return 0;
}

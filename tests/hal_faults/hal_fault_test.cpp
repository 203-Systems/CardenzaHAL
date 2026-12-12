#include "esp_stub.h"
#include "cardenzaHAL.h"
#include "audio/codec/es8156.h"
#include "audio/internal/codec_volume.h"
#include "audio/internal/duck.h"
#include "hooks/hooks.h"
#include "system/internal/settings_hooks.h"
#include "system/settings_appliers.h"
#include "system/settings_logic.h"
#include "storage/internal/lend.h"
#include "storage/internal/space.h"

#include <iostream>
#include <stdexcept>

namespace {
void Require(bool value, const char* message) { if (!value) throw std::runtime_error(message); }

void Keyboard(const std::string& fault)
{
  Fake::fail = fault;
  Require(!CardenzaHAL::Init(), "HAL accepted a failed keyboard initialization");
  Require(!CardenzaHAL::LastInitReport().keyboard, "keyboard success was falsely reported");
  Require(Fake::tasks == 0 && Fake::mutexes == 0 && Fake::timers == 0, "failed keyboard initialization leaked resources");
  Fake::fail.clear();
  Require(CardenzaHAL::Init() && CardenzaHAL::LastInitReport().keyboard, "keyboard could not retry");
  Require(Fake::tasks == 1 && Fake::mutexes == 1 && Fake::timers == 1, "keyboard retry acquired duplicate resources");
  const int created = Fake::taskCreates;
  Require(CardenzaHAL::Keyboard::init() && CardenzaHAL::Init() && Fake::taskCreates == created,
          "repeated initialization started another scan task");
}

void Display(const std::string& fault)
{
  CardenzaHAL::Display::SetBrightness(140);
  Fake::fail = fault;
  Require(!CardenzaHAL::Display::Init(), "display accepted injected initialization failure");
  const int previousInits = Fake::panelInits;
  Fake::fail.clear();
  Require(CardenzaHAL::Display::Init(), "display could not retry after partial initialization");
  Require(Fake::panelCreates == 1 && Fake::panelInits > previousInits, "display skipped configuration or leaked a panel on retry");
  Require(!Fake::dmaPending && Fake::draws == 0 && Fake::backlightDuty == 0,
          "display initialization sent pixels or revealed an incomplete first frame");
  Require(CardenzaHAL::Display::GetBrightness() == 140, "display retry lost requested brightness");
  const int draws = Fake::draws;
  Require(CardenzaHAL::Display::Init() && Fake::draws == draws, "healthy display initialization cleared the screen again");
}

void Codec(bool wrongState)
{
  using namespace CardenzaHAL::Audio;
  Require(!SetVolume(42) && Fake::i2cCalls == 0 && GetTxChannel() == nullptr,
          "volume setter initialized audio implicitly");
  if (wrongState) Fake::registers[0x0c] = 0;
  else Fake::fail = "i2c";
  Require(!Init() && !IsCodecReady(), "HAL audio initialization accepted a bad codec");
  Require(GetTxChannel() != nullptr && !GetTxChannel()->enabled, "failed codec startup left temporary TX clocks running");
  const int calls = Fake::i2cCalls;
  Require(!Init() && Fake::i2cCalls == calls, "codec retry ignored its backoff");
  Fake::fail.clear(); Fake::registers[0x0c] = 0x60; Fake::now += 1000001;
  Require(Init() && IsCodecReady() && !GetTxChannel()->enabled, "HAL could not initialize codec on retry and leave TX ready");
  Require(Fake::registers[0x14] == (42 * 191 + 50) / 100, "codec recovery lost requested volume");
  Require(GetTxChannel()->slotMode == I2S_SLOT_MODE_STEREO, "default TX must consume stereo frames");
  Require(Init(I2S_SLOT_MODE_MONO) && GetTxChannel()->slotMode == I2S_SLOT_MODE_MONO, "explicit mono TX failed");
  Require(Init() && GetTxChannel()->slotMode == I2S_SLOT_MODE_STEREO, "default init must restore stereo");
  Require(i2s_channel_enable(GetTxChannel()) == ESP_OK, "TX enable failed");
  Fake::fail = "i2c";
  Require(!SetVolume(61) && !IsCodecReady(), "failed volume write was reported successful");
  Fake::fail.clear(); Fake::now += 1000001;
  const int failedCalls = Fake::i2cCalls;
  Require(!SetVolume(61) && Fake::i2cCalls == failedCalls, "volume setter took over codec recovery");
  Require(Init() && GetTxChannel()->enabled && Fake::registers[0x14] == (61 * 191 + 50) / 100,
          "HAL recovery stopped caller-owned TX or lost volume");
  Require(StandbyCodec() && !IsCodecReady() && Fake::registers[0x14] == 0, "standby did not mute output");
  const int standbyCalls = Fake::i2cCalls;
  Require(!SetVolume(28) && !Init() && Fake::i2cCalls == standbyCalls,
          "volume update or ordinary Init woke a codec while the microphone owned its pin");
  Require(i2s_channel_disable(GetTxChannel()) == ESP_OK && RestoreOutputPins(), "TX route restore failed");
  Require(Init() && !GetTxChannel()->enabled && Fake::registers[0x14] == (28 * 191 + 50) / 100,
          "HAL did not restore the cached level after standby");
}

void Storage(bool unmountFailure)
{
  using namespace CardenzaHAL::Storage;
  Require(Init() && IsMounted() && GetCapacity() == 1024 * 512, "initial SD mount failed");
  Require(Init() && Fake::mounts == 1 && Fake::statusChecks == 0, "healthy mount added card probing");
  Require(CheckAfterIoError() && IsMounted(), "a file-level error incorrectly unmounted a responding card");
  Fake::cardResponds = false;
  Require(!CheckAfterIoError() && !IsMounted() && GetCapacity() == 0, "lost card remained mounted");
  Require(Fake::unmounts == 0, "failure notification immediately tore down the filesystem");
  Fake::cardResponds = true;
  if (unmountFailure)
  {
    Fake::fail = "unmount";
    Require(!Init() && !IsMounted(), "VFS teardown failure was ignored");
    Fake::fail.clear();
  }
  Require(Init() && IsMounted() && Fake::mounts == 2 && Fake::unmounts == 1,
          "card replacement did not release the old card exactly once and mount again");
  // ESP-IDF's SD driver resets GPIO0 (HOME) when it lets the slot go: after an unmount and after a failed
  // mount the HAL gives the side key its input back.
  const int restores = Fake::funcButtonRestores;
  Fake::cardResponds = false;
  Require(!CheckAfterIoError(), "lost card remained mounted");
  Fake::cardResponds = true;
  Fake::fail = "mount";
  Require(!Init() && !IsMounted(), "a failed mount reported a card");
  Fake::fail.clear();
  Require(Fake::funcButtonRestores == restores + 2, "HOME (GPIO0) not restored after the SD driver let the slot go");
}

// The card lent to a computer as a USB drive (storage/internal/lend.h, usb/drive.h): the file system lets it go once,
// nothing mounts it while it is lent, it comes back mounted, and a file system that would not let go keeps it.
void StorageLend(bool unmountFailure)
{
    using namespace CardenzaHAL::Storage;
    Require(Init() && IsMounted() && !LentToComputer(), "initial SD mount failed");
    const int restores = Fake::funcButtonRestores;
    if (unmountFailure)
    {
        Fake::fail = "unmount";
        Require(!detail::Lend() && !LentToComputer() && !IsMounted(), "a file system that did not let go counted as lent");
        Fake::fail.clear();
        Require(Fake::funcButtonRestores == restores + 1, "HOME (GPIO0) not restored after the SD driver let the slot go");
        // The card is not lent: the next Init mounts it as after any lost card.
        Require(Init() && IsMounted(), "the card did not come back after a failed lend");
        return;
    }
    const int mounts = Fake::mounts, unmounts = Fake::unmounts;
    Require(detail::Lend() && LentToComputer() && !IsMounted(), "lend did not unmount the file system");
    Require(Fake::unmounts == unmounts + 1 && Fake::funcButtonRestores == restores + 1,
            "lend did not let the card go exactly once (and give HOME its input back)");
    Require(detail::Lend() && Fake::unmounts == unmounts + 1, "lending twice let the card go twice");
    // While lent: no mount, no probe, no I/O error handling of the firmware's.
    Require(!Init() && !IsMounted() && Fake::mounts == mounts, "Init mounted a card the computer has");
    Require(!CheckAfterIoError() && Fake::statusChecks == 0, "a lent card was probed for the firmware");
    Require(detail::GiveBack() && IsMounted() && !LentToComputer() && Fake::mounts == mounts + 1,
            "the card did not come back mounted");
    // Lent with no card mounted (none at start): nothing to unmount; given back without a card: not mounted.
    Fake::cardResponds = false;
    Require(!CheckAfterIoError() && !IsMounted(), "lost card remained mounted");
    Fake::cardResponds = true;
    Require(detail::Lend() && LentToComputer(), "a lost card was not lent");
    Fake::fail = "mount";
    Require(!detail::GiveBack() && !IsMounted() && !LentToComputer(), "a card that is gone came back mounted");
    Fake::fail.clear();
    Require(Init() && IsMounted(), "the firmware could not mount the card again");
}

// Storage::FreeBytes: counted by the card's task (inline on a computer), never twice while one is asked, adjusted by
// what the library writes and frees, unknown again after the card goes (unmount, lend, lost) until counted again.
void StorageFree(bool countFails)
{
  using namespace CardenzaHAL::Storage;
  Require(Init() && IsMounted(), "initial SD mount failed");
  Fake::cardFreeBytes = 300 * 1024;
  if (countFails)
  {
    Fake::fail = "free";
    const int counts = Fake::freeCounts;
    Require(FreeBytes() == 0 && !FreeBytesKnown() && Fake::freeCounts > counts, "a failed count gave a free space");
    Fake::fail.clear();
    Require(FreeBytesKnown() && FreeBytes() == 300 * 1024, "the count was not asked again after it failed");
    return;
  }
  const int counts = Fake::freeCounts;
  Require(FreeBytes() == 300 * 1024 && FreeBytesKnown(), "free space not counted");
  Require(FreeBytes() == 300 * 1024 && Fake::freeCounts == counts + 1, "a known free space was counted again");
  detail::AdjustFreeBytes(100 * 1024);
  Require(FreeBytes() == 200 * 1024, "a write did not take from the free space");
  detail::AdjustFreeBytes(-50 * 1024);
  Require(FreeBytes() == 250 * 1024, "a removal did not give back to the free space");
  detail::AdjustFreeBytes(1024 * 1024);
  Require(FreeBytes() == 0, "the free space went below zero");
  // A minute later the count is taken again (a firmware's own writes outside the library).
  Fake::now += 61LL * 1000 * 1000;
  Require(FreeBytes() == 300 * 1024 && Fake::freeCounts == counts + 2, "an old count was not taken again");
  // Lent: unknown, no count; back: counted again.
  Require(detail::Lend() && !FreeBytesKnown() && FreeBytes() == 0 && Fake::freeCounts == counts + 2, "a lent card's space was counted");
  Require(detail::GiveBack() && FreeBytes() == 300 * 1024 && Fake::freeCounts == counts + 3, "the card back was not counted again");
  // Lost: unknown.
  Fake::cardResponds = false;
  Require(!CheckAfterIoError() && !FreeBytesKnown() && FreeBytes() == 0, "a lost card kept its free space");
  Fake::cardResponds = true;
  Require(Init() && FreeBytes() == 300 * 1024, "the card mounted again was not counted");
  RefreshFreeBytes();
  Require(Fake::freeCounts == counts + 5, "RefreshFreeBytes did not count");
}

void Infrared()
{
  Fake::fail = "carrier";
  Require(!CardenzaHAL::IR::Init(), "carrier setup error was ignored");
  Fake::fail.clear();
  Require(CardenzaHAL::IR::Init() && Fake::carrierHz == 38000 && Fake::carrierDuty > 0.3f && Fake::carrierDuty < 0.4f,
          "NEC carrier was not configured");
  for (unsigned address = 0; address < 256; ++address)
    for (unsigned command = 0; command < 256; ++command)
    {
      CardenzaHAL::IR::Send(address, command);
      const auto word = Fake::irFrame;
      Require((word & 255) == address && ((word >> 8) & 255) == (address ^ 255) &&
              ((word >> 16) & 255) == command && (word >> 24) == (command ^ 255),
              "NEC payload/inverse bytes were corrupted");
    }
}

void InitOwnership()
{
  Fake::fail = "i2c";
  Require(!CardenzaHAL::Init() && !CardenzaHAL::LastInitReport().audio,
          "HAL reported ready before codec initialization succeeded");
  Fake::fail.clear(); Fake::now += 1000001;
  Require(CardenzaHAL::Init() && CardenzaHAL::LastInitReport().audio &&
          CardenzaHAL::Audio::IsCodecReady() && !CardenzaHAL::Audio::GetTxChannel()->enabled,
          "HAL initialization did not own codec setup and restore stopped TX");
}

// System::EnterDeepSleep deletes the I2C bus, which ESP-IDF allows only with no device on it: Release takes
// the codec off (once), and Init binds it again.
void CodecRelease()
{
  namespace ES8156 = CardenzaHAL::Audio::Codec::ES8156;
  Require(ES8156::Init() && ES8156::IsEnabled() && Fake::i2cDevices == 1, "the codec was not bound on the bus");
  ES8156::Release();
  Require(Fake::i2cDevices == 0 && !ES8156::IsEnabled(), "Release left the codec on the bus");
  ES8156::Release();
  Require(Fake::i2cDevices == 0, "a second Release removed a device that was not there");
  Require(ES8156::Init() && ES8156::IsEnabled() && Fake::i2cDevices == 1, "Init did not bind the codec again after Release");
  // System::EnterDeepSleep emits BeforeDeepSleep, which the codec registered for when it bound (once).
  CardenzaHAL::Hooks::Emit(CardenzaHAL::Hooks::Event::BeforeDeepSleep);
  Require(Fake::i2cDevices == 0 && !ES8156::IsEnabled(), "BeforeDeepSleep left the codec on the bus");
  Require(ES8156::Init() && Fake::i2cDevices == 1, "Init did not bind the codec again after the deep sleep's release");
}

// One output level whichever way it is set (the board's volume setting and volume-check set the register, a firmware
// sets a percent): the codec's start, its restart after the microphone had its pin, and the fade around a flash
// write (Duck) all come back to exactly the register set last, never louder (the user, 2026-12-01: volume-check's
// -42 dB jumped to the board's old -10 dB in headphones after a settings write ducked to the percent).
void CodecRegister()
{
  using namespace CardenzaHAL::Audio;
  // Set before the codec runs: kept, and the codec starts at it.
  Require(!detail::SetVolumeRegister(107) && detail::VolumeRegister() == 107 && Fake::i2cCalls == 0,
          "a register set before the codec ran was not kept, or woke the codec");
  Fake::volumePeak = -1;
  Require(Init() && IsCodecReady() && Fake::registers[0x14] == 107 && Fake::volumePeak <= 107,
          "the codec did not start at the register set");
  Require(GetVolume() == (107 * 100 + 95) / 191, "GetVolume is not the percent nearest the register");
  // A flash write: down to silence and back to exactly that register, never above it.
  Fake::volumePeak = -1;
  detail::Duck(true);
  Require(Fake::registers[0x14] == 0 && Fake::volumePeak <= 107, "Duck did not fade the output down from its register");
  detail::Duck(false);
  Require(Fake::registers[0x14] == 107 && Fake::volumePeak <= 107, "Duck came back to another level than the register set");
  // A level set while ducked is kept for the way back up, not written into the silence.
  detail::Duck(true);
  Require(detail::SetVolumeRegister(95) && Fake::registers[0x14] == 0, "a level set during a flash write was heard");
  Fake::volumePeak = -1;
  detail::Duck(false);
  Require(Fake::registers[0x14] == 95 && Fake::volumePeak <= 95, "Duck did not come back to the level set meanwhile");
  // A firmware's percent replaces it, and Duck comes back to the percent's register.
  Require(SetVolume(50) && Fake::registers[0x14] == Codec::ES8156::RegisterForPercent(50) && detail::VolumeRegister() == 96,
          "a percent did not set the register");
  detail::Duck(true);
  detail::Duck(false);
  Require(Fake::registers[0x14] == 96, "Duck lost a firmware's percent");
  // And a register replaces the percent again.
  Require(detail::SetVolumeRegister(35) && Fake::registers[0x14] == 35 && GetVolume() == 18, "a register did not replace the percent");
  detail::Duck(true);
  detail::Duck(false);
  Require(Fake::registers[0x14] == 35, "Duck went back to an older percent");
  // Above 0 dB is the codec's clipping digital gain: never.
  Require(detail::SetVolumeRegister(250) && Fake::registers[0x14] == 191, "a register above 0 dB reached the codec");
  Require(detail::SetVolumeRegister(35), "the codec did not take the register");
  // The microphone takes the pin: standby, then the codec restarts at the register.
  Require(i2s_channel_enable(GetTxChannel()) == ESP_OK, "TX enable failed");
  Require(StandbyCodec() && Fake::registers[0x14] == 0, "standby did not mute the output");
  Require(!detail::SetVolumeRegister(40) && Fake::registers[0x14] == 0, "a level set in standby woke the codec");
  Require(i2s_channel_disable(GetTxChannel()) == ESP_OK && RestoreOutputPins(), "TX route restore failed");
  Fake::volumePeak = -1;
  Require(Init() && Fake::registers[0x14] == 40 && Fake::volumePeak <= 40, "the codec restarted at another level than the register set");
  // A failed write: the codec restarts (after its back-off) at the register, not at an older level.
  Fake::fail = "i2c";
  Require(!detail::SetVolumeRegister(60) && !IsCodecReady(), "a failed register write counted as done");
  Fake::fail.clear(); Fake::now += 1000001;
  Fake::volumePeak = -1;
  Require(Init() && Fake::registers[0x14] == 60 && Fake::volumePeak <= 60, "the codec's retry lost the register");
  // A codec that restarts while a flash write holds the output down starts silent, then comes up.
  detail::Duck(true);
  Require(i2s_channel_enable(GetTxChannel()) == ESP_OK && StandbyCodec(), "standby failed");
  Require(i2s_channel_disable(GetTxChannel()) == ESP_OK && RestoreOutputPins() && Init(), "restart failed");
  Require(Fake::registers[0x14] == 0, "a codec restarted during a flash write was heard");
  detail::Duck(false);
  Require(Fake::registers[0x14] == 60, "the output did not come back after the flash write");
}

// The board's settings reach the drivers through what each registered at its start (system/settings_appliers.h):
// the volume as the codec's register, the fade around a flash write before anything else and the way back up last,
// and an applier registered after the settings were read starts at them.
int g_seenRegister = -1, g_seenLanguage = -1;
void ObserveFlashGuard(bool) { g_seenRegister = Fake::registers[0x14]; }
void ObserveLanguage(int value) { g_seenLanguage = value; }
void ObserveLanguageToo(int value) { g_seenLanguage = value + 100; }

void SettingsAppliers()
{
  using namespace CardenzaHAL;
  namespace S = Settings;
  Require(Audio::Init() && Audio::IsCodecReady(), "the codec did not start");
  S::detail::Apply(S::Id::Volume, 43);
  const int level43 = S::detail::VolumeRegister(43);
  Require(Audio::detail::VolumeRegister() == level43 && Fake::registers[0x14] == level43, "the volume's applier did not set the codec");
  Require(S::OnFlashWrite(ObserveFlashGuard, 5) && S::OnFlashWrite(ObserveFlashGuard, 5), "a flash guard was refused");
  S::detail::GuardFlashWrite(true);
  Require(Fake::registers[0x14] == 0 && g_seenRegister == 0, "the codec was not faded out before the other guards");
  S::detail::GuardFlashWrite(false);
  Require(Fake::registers[0x14] == level43 && g_seenRegister == 0, "the codec came back up before the other guards were done");
  // Before the settings were read an applier waits for a change; after, a new one starts at the current value.
  S::OnChange(S::Id::Language, ObserveLanguage);
  Require(g_seenLanguage == -1, "an applier was called before the settings were read");
  S::detail::AppliersLive(1u << static_cast<int>(S::Id::Language));
  S::OnChange(S::Id::Language, ObserveLanguage);
  Require(g_seenLanguage == -1, "registering the same applier again applied it again");
  S::OnChange(S::Id::Language, ObserveLanguageToo);
  Require(g_seenLanguage == S::Get(S::Id::Language) + 100, "a new applier did not start at the value read");
}

void InitStopFailure()
{
  Fake::fail = "speaker_disable";
  Require(!CardenzaHAL::Audio::Init() && !CardenzaHAL::Audio::IsCodecReady(),
          "temporary TX shutdown failure was hidden");
  Fake::fail.clear(); Fake::now += 1000001;
  Require(CardenzaHAL::Audio::Init() && !CardenzaHAL::Audio::GetTxChannel()->enabled,
          "HAL could not retire its temporary startup clocks on retry");
}

}

int main(int argc, char** argv)
{
  try
  {
    Require(argc == 3, "expected module and fault");
    const std::string module = argv[1], fault = argv[2];
    if (module == "keyboard") Keyboard(fault);
    else if (module == "display") Display(fault);
    else if (module == "codec")
    {
      if (fault == "ownership") InitOwnership();
      else if (fault == "stop") InitStopFailure();
      else if (fault == "release") CodecRelease();
      else if (fault == "register") CodecRegister();
      else if (fault == "settings") SettingsAppliers();
      else Codec(fault == "state");
    }
    else if (module == "storage") Storage(fault == "unmount");
    else if (module == "storage_lend") StorageLend(fault == "unmount");
    else if (module == "storage_free") StorageFree(fault == "free");
    else if (module == "ir") Infrared();
    else throw std::runtime_error("unknown module");
    std::cout << module << '/' << fault << " passed\n";
  }
  catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}

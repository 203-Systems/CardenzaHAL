#pragma once

// Audio samples from the SD card: sample/sample_reader.h on the board's files and RAMs. A firmware includes this:
//
//   #include "sample/sample.h"
//   namespace Sample = CardenzaHAL::Sample;
//
//   Sample::Sample kick;  // int16, mono, in PSRAM (256 KB of it left free)
//   Sample::LoadOptions options;
//   options.conversion = {Sample::Type::Int16, Sample::Channels::Mono};
//   if (Sample::Error e = Sample::Load("Samples/kick.wav", kick, options); e != Sample::Error::None)
//       printf("kick: %s\n", Sample::ErrorText(e));
//
// Paths are absolute ("/sdcard/...") or relative to the firmware's folder on the card (Storage::AppPath:
// "Samples/kick.wav" is /sdcard/Apps/<AppName>/Samples/kick.wav). A path on the card without a card mounted (or while
// it is lent to a computer) is Error::NoCard. After ReadFailed or WriteFailed the firmware calls
// Storage::CheckAfterIoError() from its own task, as after any failed card operation. Everything here reads the card
// on the calling task: never the audio thread, never an interrupt. The guide: docs/SAMPLES.md.

#include <string>
#include <string_view>

#include "sample/file_source.h"
#include "sample/sample_reader.h"

namespace CardenzaHAL::Sample {

    // The board's RAMs through ESP-IDF's heap_caps: PSRAM (MALLOC_CAP_SPIRAM), internal RAM (MALLOC_CAP_INTERNAL |
    // MALLOC_CAP_8BIT) and internal DMA-capable RAM (that and MALLOC_CAP_DMA, the bounce block's).
    Heaps& BoardHeaps();

    // A path as the functions below take it: absolute as it is, anything else below the firmware's folder.
    std::string ResolvePath(std::string_view path);

    Error Probe(const char* path, Info& info, const ProbeOptions& options = {});
    Error Load(const char* path, Sample& sample, const LoadOptions& options = {});
    // The stream owns the file until it is closed: one of the 5 files the HAL lets be open on the card at once
    // (storage/storage.cpp), so a firmware streams a few files, not dozens.
    Error Open(const char* path, Stream& stream, const StreamOptions& options = {});
    // `from` as a PCM16 WAV at `to`, replaced whole as storage/files.h's AtomicWriter does it: written to `to` + ".tmp",
    // synced, then put in place (a file there is replaced only once the new one is whole, and the power going at any
    // moment leaves the old file or the new one; the .tmp is removed after a failure or a cancel). `from` may be `to`.
    // A write to the card that fails was already reported (Storage::CheckAfterIoError).
    Error Transcode(const char* from, const char* to, const TranscodeOptions& options = {}, TranscodeResult* result = nullptr);

}  // namespace CardenzaHAL::Sample

#pragma once

// The inside of sample/sample_reader.h (pure: no ESP-IDF). A file is read through `Bytes` (the bounce block),
// parsed and decoded by a `Decoder` (one per codec), and what it decodes is converted by `Convert`. Every block the
// library takes for itself comes from `WorkHeap` (the work pool, with its floor).

#include <cstddef>
#include <cstdint>
#include <new>

#include "sample/sample_reader.h"

#include "sample/internal/config.h"

namespace CardenzaHAL::Sample::Internal {

    inline constexpr std::size_t kSector = 512;
    inline constexpr unsigned kMaxChunks = 256;  // chunks a container may have before it is refused (BadHeader)

    // Little- and big-endian numbers from bytes at any alignment.
    inline uint16_t Le16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
    inline uint32_t Le32(const uint8_t* p)
    {
        return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) |
               (static_cast<uint32_t>(p[3]) << 24);
    }
    inline uint64_t Le64(const uint8_t* p) { return Le32(p) | (static_cast<uint64_t>(Le32(p + 4)) << 32); }
    inline uint16_t Be16(const uint8_t* p) { return static_cast<uint16_t>((p[0] << 8) | p[1]); }
    inline uint32_t Be32(const uint8_t* p)
    {
        return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) | (static_cast<uint32_t>(p[2]) << 8) |
               static_cast<uint32_t>(p[3]);
    }
    inline void PutLe16(uint8_t* p, uint32_t v) { p[0] = static_cast<uint8_t>(v); p[1] = static_cast<uint8_t>(v >> 8); }
    inline void PutLe32(uint8_t* p, uint32_t v)
    {
        PutLe16(p, v);
        PutLe16(p + 2, v >> 16);
    }
    inline bool Tag(const uint8_t* p, const char* tag) { return p[0] == tag[0] && p[1] == tag[1] && p[2] == tag[2] && p[3] == tag[3]; }

    // ---- Memory -------------------------------------------------------------------------------------------------

    // Room for `bytes` in `heap` above `floor`: free room and the largest free block.
    bool Room(Heaps& heaps, Heap heap, std::size_t bytes, std::size_t floor);
    // A block of `bytes` from `pool` (Buffer is not one), checked against the floors. `placed` says where it went.
    Error AllocateBlock(Heaps& heaps, const Work& work, Pool pool, std::size_t bytes, void*& block, Pool& placed);
    void FreeBlock(Heaps& heaps, Allocator* allocator, Pool placed, void* block);

    // The library's own memory while it works (decoders' state, decoded blocks): from Work::workPool. Each block
    // remembers its size and where it went, so the decoders' realloc works and everything is freed the same way.
    class WorkHeap {
    public:
        void Begin(Heaps& heaps, const Work& work)
        {
            heaps_ = &heaps;
            work_ = work;
        }
        void* Allocate(std::size_t bytes);
        void* Reallocate(void* block, std::size_t bytes);
        void Free(void* block);
        // An object of the library's: constructed in a block of the work pool, null without room.
        template <class T, class... A>
        T* New(A&&... args)
        {
            void* block = Allocate(sizeof(T));
            return block != nullptr ? new (block) T(static_cast<A&&>(args)...) : nullptr;
        }
        template <class T>
        void Delete(T* object)
        {
            if (object == nullptr) return;
            object->~T();
            Free(object);
        }
        Heaps& GetHeaps() { return *heaps_; }
        const Work& GetWork() const { return work_; }
        bool OutOfMemory() const { return outOfMemory_; }
        void ClearOutOfMemory() { outOfMemory_ = false; }
        std::size_t InUse() const { return inUse_; }
        std::size_t Peak() const { return peak_; }

    private:
        Heaps* heaps_ = nullptr;
        Work work_;
        std::size_t inUse_ = 0;
        std::size_t peak_ = 0;
        bool outOfMemory_ = false;
    };

    // ---- The file ----------------------------------------------------------------------------------------------

    // The file's bytes through the bounce block: each refill reads whole sectors from a sector boundary into it
    // (FatFs then reads them straight into the block with one card command), and everything is copied out of it.
    // A source that is in memory (MemorySource) is read in place.
    class Bytes {
    public:
        void Begin(Source& source, uint8_t* bounce, std::size_t capacity);
        uint64_t Size() const { return size_; }
        // The bytes from `offset` in memory: at least `want` of them unless the file ends first (`available` says how
        // many there are from `offset` on, 0 at or past the end). `want` is at most MaxPeek().
        Error Peek(uint64_t offset, std::size_t want, const uint8_t*& data, std::size_t& available);
        std::size_t MaxPeek() const { return direct_ != nullptr ? SIZE_MAX : capacity_ - (kSector - 1); }
        // Exactly `bytes` from `offset`, copied (Truncated when the file ends first).
        Error ReadExact(uint64_t offset, void* destination, std::size_t bytes);
        // The decoders' stream: reads at the cursor (fewer bytes at the end of the file, or after a read error:
        // Failed()), seeks it (origin 0 the start, 1 the cursor, 2 the end), says where it is.
        std::size_t Read(void* destination, std::size_t bytes);
        bool Seek(int64_t offset, int origin);
        uint64_t Cursor() const { return cursor_; }
        bool Failed() const { return failed_; }

    private:
        Source* source_ = nullptr;
        const uint8_t* direct_ = nullptr;
        uint8_t* bounce_ = nullptr;
        std::size_t capacity_ = 0;
        uint64_t size_ = 0;
        uint64_t windowStart_ = 0;
        std::size_t windowBytes_ = 0;
        uint64_t cursor_ = 0;
        bool failed_ = false;
    };

    // ---- Decoders ----------------------------------------------------------------------------------------------

    // Decoded frames, all channels interleaved, in the decoder's own format; valid until the decoder's next call.
    struct Chunk {
        const uint8_t* data = nullptr;
        uint32_t frames = 0;
        Format format = Format::S16;
        bool bigEndian = false;
    };

    // ---- The calling task's stack ----------------------------------------------------------------------------
    // What each step needs below the point it is checked at (Heaps::StackLeft), measured for the board (xtensa GCC
    // 13.2, ESP-IDF 5.3.5, -fstack-usage and -fcallgraph-info: the deepest path at -O2, -Os and -Og, the larger), plus
    // 2 KB: a read callback, the card's read path below it (VFS, FatFs, the SDMMC driver: about 1 KB) and 512 bytes
    // for an interrupt's frame. The deepest paths: opening FLAC 5.8 KB (dr_flac), Ogg Vorbis 4.8 KB (stb_vorbis), MP3
    // 2.9 KB (dr_mp3), WAV / AIFF 0.7 KB; decoding or seeking Vorbis 3.4 KB, MP3 1.8 KB, FLAC 1.2 KB, ADPCM 0.9 KB.
    // Without optimisation (-O0, ESP-IDF's "None") dr_flac alone keeps a 12 KB frame: the second set, measured the same
    // way with 3 KB for the rest. Measure again when a decoder or ESP-IDF changes (docs/SAMPLES.md, "Stack").
#if defined(__OPTIMIZE__)
    constexpr std::size_t kStackDetect = 2560;       // OpenAny: the file's first bytes, before an opener's own check
    constexpr std::size_t kStackOpenRiff = 3072;     // WAV, AIFF and the rest of riff.cpp
    constexpr std::size_t kStackOpenMp3 = 5120;
    constexpr std::size_t kStackOpenFlac = 8192;
    constexpr std::size_t kStackOpenVorbis = 7680;
    constexpr std::size_t kStackDecodePcm = 2560;    // PCM, float, A-law, mu-law (and the card's write path)
    constexpr std::size_t kStackDecodeAdpcm = 3584;
    constexpr std::size_t kStackDecodeFlac = 3584;
    constexpr std::size_t kStackDecodeMp3 = 4096;
    constexpr std::size_t kStackDecodeVorbis = 6144;
#else
    constexpr std::size_t kStackDetect = 3584;
    constexpr std::size_t kStackOpenRiff = 4608;
    constexpr std::size_t kStackOpenMp3 = 6656;
    constexpr std::size_t kStackOpenFlac = 21504;
    constexpr std::size_t kStackOpenVorbis = 9216;
    constexpr std::size_t kStackDecodePcm = 4096;
    constexpr std::size_t kStackDecodeAdpcm = 5120;
    constexpr std::size_t kStackDecodeFlac = 18432;
    constexpr std::size_t kStackDecodeMp3 = 6144;
    constexpr std::size_t kStackDecodeVorbis = 8704;
#endif
    inline Error RoomOnStack(Heaps& heaps, std::size_t need) { return heaps.StackLeft() >= need ? Error::None : Error::StackTooSmall; }

    class Decoder {
    public:
        virtual ~Decoder() = default;
        // What Next and Seek need of the calling task's stack (kStackDecode...).
        virtual std::size_t StackNeed() const = 0;
        // The frames from Position() on, at most `most` (and at most to Info::frames); 0 at the end.
        virtual Error Next(uint32_t most, Chunk& chunk) = 0;
        // Exact: the next Next starts at `frame` (< Info::frames).
        virtual Error Seek(uint32_t frame) = 0;
        uint32_t Position() const { return position_; }

    protected:
        uint32_t position_ = 0;
    };

    // What every decoder works with.
    struct Context {
        Source* source = nullptr;
        Bytes bytes;
        WorkHeap heap;
    };

    // Each format's opener: fills `info` and makes its decoder in ctx.heap (null `decoder` to probe only, where
    // that is cheaper). NotAudio when the file is not of its kind.
    Error OpenRiff(Context& ctx, Info& info, Decoder** decoder);    // WAV, RIFX, RF64, BW64, Wave64, AIFF, AIFF-C
    Error OpenFlac(Context& ctx, Info& info, Decoder** decoder);    // FLAC, Ogg FLAC
    Error OpenMp3(Context& ctx, Info& info, Decoder** decoder, uint32_t seekPoints);
    Error OpenVorbis(Context& ctx, Info& info, Decoder** decoder);  // Ogg Vorbis
    // Which of them (from the file's first bytes) and its opener's result.
    Error OpenAny(Context& ctx, Info& info, Decoder** decoder, uint32_t mp3SeekPoints);

    // A loop from the Vorbis comments LOOPSTART with LOOPLENGTH or LOOPEND (frames; RPG Maker's and others' way) of a
    // native FLAC's VORBIS_COMMENT block, an Ogg FLAC's or an Ogg Vorbis's comment packet. Read in place (comments
    // longer than 64 bytes, pictures among them, are skipped, never loaded). Info::frames must be known.
    void ReadFlacComments(Bytes& bytes, Info& info);
    void ReadOggComments(Bytes& bytes, Info& info, bool flac);

    // ---- Conversion --------------------------------------------------------------------------------------------

    struct Plan {
        Format in = Format::S16;
        bool bigEndian = false;
        uint16_t channels = 0;  // the chunk's
        Format out = Format::S16;
        uint16_t outChannels = 0;
        Channels mode = Channels::Keep;
        uint16_t pick = 0;
    };
    Plan MakePlan(const Info& info, const Conversion& conversion, Format chunkFormat, bool chunkBigEndian);
    // `frames` frames of the chunk at `in` into `out` (OutputFrameBytes each).
    void Convert(const Plan& plan, const uint8_t* in, uint32_t frames, uint8_t* out);

}  // namespace CardenzaHAL::Sample::Internal

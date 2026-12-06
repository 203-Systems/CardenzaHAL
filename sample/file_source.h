#pragma once

// Files through POSIX descriptors (ESP-IDF's VFS on the board, the web target's file system, a host's): a Source that
// reads with pread() and a Writer that writes with pwrite(), so sample/sample_reader.h reads and writes real files.
// Offsets go up to what the C library's off_t holds (2 GB on the board, FAT's files up to 4 GB).

#include <cstddef>
#include <cstdint>

#include "sample/sample_reader.h"

namespace CardenzaHAL::Sample {

    class FileSource final : public Source {
    public:
        FileSource() = default;
        ~FileSource() override { Close(); }
        FileSource(const FileSource&) = delete;
        FileSource& operator=(const FileSource&) = delete;

        Error Open(const char* path);  // OpenFailed when it cannot (no such file, a folder)
        void Close();
        bool IsOpen() const { return fd_ >= 0; }
        int Descriptor() const { return fd_; }

        uint64_t Size() const override { return size_; }
        bool Read(uint64_t offset, void* destination, std::size_t bytes, std::size_t& got) override;

    private:
        int fd_ = -1;
        uint64_t size_ = 0;
    };

    class FileWriter final : public Writer {
    public:
        FileWriter() = default;
        ~FileWriter() override { Close(); }
        FileWriter(const FileWriter&) = delete;
        FileWriter& operator=(const FileWriter&) = delete;

        Error Create(const char* path);  // a new, empty file (one there is replaced)
        bool Write(uint64_t offset, const void* data, std::size_t bytes) override;
        bool Sync();   // what was written, on the card
        bool Close();  // false when the last of it could not be written
        bool IsOpen() const { return fd_ >= 0; }

    private:
        int fd_ = -1;
    };

}  // namespace CardenzaHAL::Sample

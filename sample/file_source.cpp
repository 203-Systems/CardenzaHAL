// sample/file_source.h: pread() / pwrite() on a descriptor, retried when interrupted, never through a FILE (newlib
// reads an unbuffered FILE a byte at a time).

#include "sample/file_source.h"

#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace CardenzaHAL::Sample {

Error FileSource::Open(const char* path)
{
    Close();
    if (path == nullptr) return Error::BadArgument;
    const int fd = ::open(path, O_RDONLY);
    if (fd < 0) return Error::OpenFailed;
    struct stat about {};
    if (::fstat(fd, &about) != 0 || !S_ISREG(about.st_mode) || about.st_size < 0)
    {
        ::close(fd);
        return Error::OpenFailed;
    }
    fd_ = fd;
    size_ = static_cast<uint64_t>(about.st_size);
    return Error::None;
}

void FileSource::Close()
{
    if (fd_ >= 0) ::close(fd_);
    fd_ = -1;
    size_ = 0;
}

bool FileSource::Read(uint64_t offset, void* destination, std::size_t bytes, std::size_t& got)
{
    got = 0;
    if (fd_ < 0) return false;
    auto* out = static_cast<char*>(destination);
    while (got < bytes)
    {
        const uint64_t at = offset + got;
        if (sizeof(off_t) < 8 && at + (bytes - got) > 0x7FFFFFFFu) return false;  // past a 32-bit off_t
        const ssize_t n = ::pread(fd_, out + got, bytes - got, static_cast<off_t>(at));
        if (n < 0)
        {
            if (errno == EINTR) continue;
            return false;
        }
        if (n == 0) break;  // the end of the file
        got += static_cast<std::size_t>(n);
    }
    return true;
}

Error FileWriter::Create(const char* path)
{
    Close();
    if (path == nullptr) return Error::BadArgument;
    fd_ = ::open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    return fd_ >= 0 ? Error::None : Error::OpenFailed;
}

bool FileWriter::Write(uint64_t offset, const void* data, std::size_t bytes)
{
    if (fd_ < 0) return false;
    const auto* in = static_cast<const char*>(data);
    std::size_t done = 0;
    while (done < bytes)
    {
        const ssize_t n = ::pwrite(fd_, in + done, bytes - done, static_cast<off_t>(offset + done));
        if (n < 0)
        {
            if (errno == EINTR) continue;
            return false;
        }
        if (n == 0) return false;  // the card is full
        done += static_cast<std::size_t>(n);
    }
    return true;
}

bool FileWriter::Sync() { return fd_ >= 0 && ::fsync(fd_) == 0; }

bool FileWriter::Close()
{
    if (fd_ < 0) return true;
    const bool ok = ::close(fd_) == 0;
    fd_ = -1;
    return ok;
}

}  // namespace CardenzaHAL::Sample

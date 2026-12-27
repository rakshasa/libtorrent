#include "config.h"

#include "data/socket_file.h"

#include <atomic>
#include <cerrno>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/types.h>
#include <unistd.h>

#include "torrent/exceptions.h"
#include "torrent/net/fd.h"
#include "torrent/utils/file_stat.h"
#include "torrent/utils/log.h"

#define LT_LOG_ERROR(log_fmt, ...)                                      \
  lt_log_print(LOG_STORAGE_ERRORS, "socket_file : fd:%i " log_fmt, m_fd, __VA_ARGS__);

namespace torrent {

namespace {

// Every mmap() of a file that has just been written updates its access time, and that waits for the
// file system's journal. Only the owner of a file may turn it off. For anybody else open() fails,
// while a refused fcntl() leaves the file open, so after the first refusal only fcntl() is used.
int
open_without_access_time(const std::string& path, int flags, mode_t mode) {
#ifdef O_NOATIME
  static std::atomic<bool> open_refused{};

  if (!open_refused) {
    int fd = fd_open_file(path, flags | O_NOATIME, mode);

    if (fd != -1 || errno != EPERM)
      return fd;

    open_refused = true;
  }

  int fd = fd_open_file(path, flags, mode);

  if (fd != -1)
    ::fcntl(fd, F_SETFL, flags | O_NOATIME);

  return fd;
#else
  return fd_open_file(path, flags, mode);
#endif
}

} // namespace

bool
SocketFile::open(const std::string& path, int prot, int flags, mode_t mode) {
  close();

  if (prot & MemoryChunk::prot_read &&
      prot & MemoryChunk::prot_write)
    flags |= O_RDWR;
  else if (prot & MemoryChunk::prot_read)
    flags |= O_RDONLY;
  else if (prot & MemoryChunk::prot_write)
    flags |= O_WRONLY;
  else
    throw internal_error("torrent::SocketFile::open(...) Tried to open file with no protection flags");

  fd_type fd = open_without_access_time(path, flags, mode);

  if (fd == invalid_fd)
    return false;

  m_fd = fd;
  return true;
}

void
SocketFile::close() {
  if (!is_open())
    return;

  ::close(m_fd);

  m_fd = invalid_fd;
}

uint64_t
SocketFile::size() const {
  if (!is_open())
    throw internal_error("SocketFile::size() called on a closed file");

  utils::FileStat fs;

  return fs.update(m_fd) ? fs.size() : 0;
}

bool
SocketFile::set_size(uint64_t size) const {
  if (!is_open())
    throw internal_error("SocketFile::set_size() called on a closed file");

  if (ftruncate(m_fd, size) == -1) {
    return false;
  }

  return true;
}

bool
SocketFile::allocate([[maybe_unused]] uint64_t size, [[maybe_unused]] int flags) const {
  if (!is_open())
    throw internal_error("SocketFile::allocate() called on a closed file");

#if defined(HAVE_FALLOCATE)
  // Optimal path for modern Linux
  if (::fallocate(m_fd, 0, 0, size) == -1) {
    LT_LOG_ERROR("fallocate failed : %s", std::strerror(errno));
    return false;
  }

#elif defined(HAVE_POSIX_FALLOCATE)
  // Standard fallback path for modern BSD platforms
  // Note: Kept your specific non-blocking optimization check if still desired
  if (flags & flag_fallocate_blocking) {
    if (::posix_fallocate(m_fd, 0, size) == -1) {
      LT_LOG_ERROR("posix_fallocate failed : %s", std::strerror(errno));
      return false;
    }
  }

#elif defined(__APPLE__)
  // Native fallback for macOS (which lacks both fallocate variants)
  fstore_t fstore;
  fstore.fst_flags      = F_ALLOCATECONTIG;
  fstore.fst_posmode    = F_PEOFPOSMODE;
  fstore.fst_offset     = 0;
  fstore.fst_length     = size;
  fstore.fst_bytesalloc = 0;

  // Fallback if contiguous block allocation fails
  if (::fcntl(m_fd, F_PREALLOCATE, &fstore) == -1) {
    fstore.fst_flags = F_ALLOCATEALL;

    if (::fcntl(m_fd, F_PREALLOCATE, &fstore) == -1) {
      LT_LOG_ERROR("fcntl(,F_PREALLOCATE,) failed : %s", std::strerror(errno));
    }
  }
#endif

  return true;
}

MemoryChunk
SocketFile::create_padding_chunk(uint32_t length, int prot, int flags) {
  flags |= MemoryChunk::map_anon;

  auto ptr = static_cast<char*>(mmap(NULL, length, prot, flags, -1, 0));

  if (ptr == MAP_FAILED)
    return MemoryChunk();

  return MemoryChunk(ptr, ptr, ptr + length, prot);
}

MemoryChunk
SocketFile::create_chunk(uint64_t offset, uint32_t length, int prot, int flags) const {
  if (!is_open())
    throw internal_error("SocketFile::get_chunk() called on a closed file");

  // For some reason mapping beyond the extent of the file does not
  // cause mmap to complain, so we need to check manually here.
  if (length == 0 || offset > size() || offset + length > size())
    return MemoryChunk();

  uint32_t page_size = MemoryChunk::page_size();
  uint64_t align = offset % page_size;

  if (page_size < 4096 || page_size >= (1 << 18))
    throw internal_error("SocketFile::get_chunk() page size is out-of-bounds: " + std::to_string(page_size));

  if (align >= page_size)
    throw internal_error("SocketFile::get_chunk() alignment calculation error: " + std::to_string(align));

  auto ptr = static_cast<char*>(::mmap(nullptr, length + align, prot, flags, m_fd, offset - align));

  if (ptr == MAP_FAILED)
    return MemoryChunk();

  return MemoryChunk(ptr, ptr + align, ptr + align + length, prot);
}

} // namespace torrent

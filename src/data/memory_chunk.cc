#include "config.h"

#include "memory_chunk.h"

#include <cstdint>
#include <sys/mman.h>
#include <unistd.h>

#include "torrent/exceptions.h"

#ifdef __sun__

extern "C" int madvise(void *, size_t, int);
//#include <sys/mman.h>
//Should be the include line instead, but Solaris
//has an annoying bug wherein it doesn't declare
//madvise for C++.

#endif

namespace torrent {

uint32_t MemoryChunk::m_pagesize = getpagesize();

inline void
MemoryChunk::align_pair(uint32_t* offset, uint32_t* length) const {
  *offset += page_align();

  *length += *offset % m_pagesize;
  *offset -= *offset % m_pagesize;
}

MemoryChunk::MemoryChunk(char* ptr, char* begin, char* end, int prot) :
  m_ptr(ptr),
  m_begin(begin),
  m_end(end),
  m_prot(prot) {

  if (ptr == NULL)
    throw internal_error("MemoryChunk::MemoryChunk(...) received ptr == NULL");

  if (page_align() >= m_pagesize)
    throw internal_error("MemoryChunk::MemoryChunk(...) received an page alignment >= page size");

  if (reinterpret_cast<std::ptrdiff_t>(ptr) % m_pagesize)
    throw internal_error("MemoryChunk::MemoryChunk(...) is not aligned to a page");
}

void
MemoryChunk::unmap() {
  if (!is_valid())
    throw internal_error("MemoryChunk::unmap() called on an invalid object");

  if (munmap(m_ptr, m_end - m_ptr) != 0)
    throw internal_error("MemoryChunk::unmap() system call failed: " + std::string(std::strerror(errno)));
}

void
MemoryChunk::incore(char* buf, uint32_t offset, uint32_t length) {
  if (!is_valid())
    throw internal_error("Called MemoryChunk::incore(...) on an invalid object");

  if (!is_valid_range(offset, length))
    throw internal_error("MemoryChunk::incore(...) received out-of-range input");

  align_pair(&offset, &length);

#if USE_MINCORE

#if USE_MINCORE_UNSIGNED
  if (mincore(m_ptr + offset, length, reinterpret_cast<unsigned char*>(buf)))
#else
  if (mincore(m_ptr + offset, length, buf))
#endif
    throw storage_error("System call mincore failed: " + std::string(std::strerror(errno)));

#else // !USE_MINCORE
  // Pretend all pages are in memory.
  memset(buf, 1, pages_touched(offset, length));

#endif
}

bool
MemoryChunk::advise(uint32_t offset, uint32_t length, int advice) {
  if (!is_valid())
    throw internal_error("Called MemoryChunk::advise() on an invalid object");

  if (!is_valid_range(offset, length))
    throw internal_error("MemoryChunk::advise(...) received out-of-range input");

#if USE_MADVISE
  align_pair(&offset, &length);

  if (madvise(m_ptr + offset, length, advice) == 0)
    return true;

  else if (errno == EINVAL || (errno == ENOMEM && advice != advice_willneed) || errno == EBADF)
    throw internal_error("MemoryChunk::advise(...) " + std::string(strerror(errno)));

  else
    return false;

#else
  return true;

#endif
}

void
MemoryChunk::read_into_memory([[maybe_unused]] void* address, [[maybe_unused]] size_t length) {
#if USE_MADVISE
  auto  bytes_from_page_start = reinterpret_cast<uintptr_t>(address) % m_pagesize;
  auto* first_page            = static_cast<char*>(address) - bytes_from_page_start;

  length += bytes_from_page_start;

  // Start reading the whole range at once, the wait below alone would read it a readahead window,
  // or with random access advised a page, at a time.
  //
  // Linux reads no more than the readahead window of the disk for one call, by default 128 KiB, so
  // ask again for what may be left.
  constexpr size_t default_readahead_window = 128 << 10;

  for (size_t offset = 0; offset < length; offset += default_readahead_window)
    madvise(first_page + offset, length - offset, MADV_WILLNEED);

#ifdef MADV_POPULATE_READ
  madvise(first_page, length, MADV_POPULATE_READ);
#endif
#endif
}

bool
MemoryChunk::sync(uint32_t offset, uint32_t length, int flags) {
  if (!is_valid())
    throw internal_error("Called MemoryChunk::sync() on an invalid object");

  if (!is_valid_range(offset, length))
    throw internal_error("MemoryChunk::sync(...) received out-of-range input");

  align_pair(&offset, &length);

  return msync(m_ptr + offset, length, flags) == 0;
}

} // namespace torrent

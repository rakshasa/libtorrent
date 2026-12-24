#include "config.h"

#include "data/chunk_write_queue.h"

#include <algorithm>
#include <cassert>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <pthread.h>
#include <system_error>
#include <unistd.h>
#include <utility>

#include "data/chunk_list.h"
#include "torrent/data/file.h"
#include "torrent/system/callbacks.h"

#ifdef __linux__
#include <linux/magic.h>
#include <sys/vfs.h>

// Missing in older kernel headers.
#ifndef XFS_SUPER_MAGIC
#define XFS_SUPER_MAGIC 0x58465342
#endif
#endif

namespace torrent {

namespace {

// Chunks are read through a map, so a write must change the very pages the map shows.
//
// OpenZFS keeps a second copy of mapped pages, and before its commit f87f235903 a write could leave
// wrong bytes in a page that another thread was reading in. Network file systems may write past the
// page cache.
bool
writes_through_page_cache([[maybe_unused]] int fd) {
#ifdef __linux__
  struct statfs stat{};

  if (::fstatfs(fd, &stat) == -1)
    return false;

  switch (static_cast<uint32_t>(stat.f_type)) {
  case BTRFS_SUPER_MAGIC:
  case EXT4_SUPER_MAGIC:
  case F2FS_SUPER_MAGIC:
  case TMPFS_MAGIC:
  case XFS_SUPER_MAGIC:
    return true;
  }
#endif

  return false;
}

} // namespace

// A descriptor of our own, as the file manager may close the file at any time.
struct ChunkWriteQueue::OpenFile {
  explicit OpenFile(int fd) : fd(fd) {}
  ~OpenFile() { ::close(fd); }

  OpenFile(const OpenFile&) = delete;
  OpenFile& operator=(const OpenFile&) = delete;

  const int fd;
};

ChunkWriteQueue::~ChunkWriteQueue() {
  {
    auto lock = std::scoped_lock(m_mutex);
    m_is_stopping = true;
  }

  m_request_added.notify_all();

  for (auto& thread : m_threads)
    thread.join();

  assert(m_chunks.empty() && "ChunkWriteQueue::~ChunkWriteQueue() called with chunks that are not released.");
}

bool
ChunkWriteQueue::push(ChunkList* chunk_list, const ChunkHandle& handle, uint32_t offset, data_ptr& data, uint32_t length) {
  auto request = std::make_unique<Request>();

  if (!add_segments(request.get(), handle.chunk(), offset, data.get(), length) || !has_thread_for_request())
    return false;

  auto itr = m_chunks.find(handle.object());

  if (itr == m_chunks.end()) {
    auto chunk = chunk_list->get(handle.index(), ChunkList::get_not_hashing | ChunkList::get_writable);

    if (!chunk.is_valid())
      return false;

    auto lock = std::scoped_lock(m_mutex);
    itr = m_chunks.emplace(handle.object(), ChunkWrites{chunk_list, chunk, 0}).first;
  }

  request->chunk_list = chunk_list;
  request->node       = handle.object();
  request->writes     = &itr->second;
  request->data       = std::move(data);
  request->length     = length;

  m_bytes += length;

  {
    auto lock = std::scoped_lock(m_mutex);

    itr->second.blocks_left++;
    m_waiting_requests.push_back(std::move(request));
  }

  m_request_added.notify_one();
  return true;
}

void
ChunkWriteQueue::remove(ChunkList* chunk_list) {
  std::vector<request_ptr> removed;
  std::vector<ChunkHandle> handles;

  {
    auto lock = std::unique_lock(m_mutex);

    auto remove_requests = [&](auto& requests) {
        auto first = std::stable_partition(requests.begin(), requests.end(),
                                           [&](auto& request) { return request->chunk_list != chunk_list; });

        std::move(first, requests.end(), std::back_inserter(removed));
        requests.erase(first, requests.end());
      };

    remove_requests(m_waiting_requests);

    for (auto& request : removed) {
      request->writes->blocks_left--;
      m_bytes -= request->length;
    }

    m_chunk_written.wait(lock, [&] {
        return std::none_of(m_chunks.begin(), m_chunks.end(), [&](const auto& chunk) {
            return chunk.second.chunk_list == chunk_list && chunk.second.blocks_left != 0;
          });
      });

    remove_requests(m_written_requests);

    for (auto itr = m_chunks.begin(); itr != m_chunks.end(); ) {
      if (itr->second.chunk_list != chunk_list) {
        ++itr;
        continue;
      }

      handles.push_back(itr->second.handle);
      itr = m_chunks.erase(itr);
    }
  }

  // The disk thread might be waiting for a block that was dropped.
  m_chunk_written.notify_all();

  for (auto& handle : handles)
    chunk_list->release(&handle, ChunkList::release_default);

  m_errors.erase(chunk_list);

  resume_readers();
}

bool
ChunkWriteQueue::has_error(const ChunkList* chunk_list) {
  auto lock = std::scoped_lock(m_mutex);

  return std::any_of(m_written_requests.begin(), m_written_requests.end(), [chunk_list](const auto& request) {
      return request->chunk_list == chunk_list && request->error != 0;
    });
}

void
ChunkWriteQueue::add_reader(void* reader, slot_void slot) {
  m_readers.emplace_back(reader, std::move(slot));
}

void
ChunkWriteQueue::remove_reader(void* reader) {
  std::erase_if(m_readers, [reader](const auto& r) { return r.first == reader; });
}

void
ChunkWriteQueue::wait_until_written(const ChunkListNode* node) {
  auto lock = std::unique_lock(m_mutex);

  m_chunk_written.wait(lock, [this, node] {
      auto itr = m_chunks.find(node);
      return itr == m_chunks.end() || itr->second.blocks_left == 0;
    });
}

bool
ChunkWriteQueue::add_segments(Request* request, Chunk* chunk, uint32_t offset, const char* data, uint32_t length) {
  for (auto part = chunk->at_position(offset); length != 0; ++part) {
    uint32_t part_length = std::min(length, part->remaining_from(offset));

    if (part->file() == nullptr)
      return false;

    if (!part->file()->is_padding()) {
      auto file = open_file(part->file());

      if (file == nullptr)
        return false;

      request->segments.push_back({std::move(file), part->file_offset() + (offset - part->position()), data, part_length});
    }

    offset += part_length;
    data   += part_length;
    length -= part_length;
  }

  return true;
}

std::shared_ptr<ChunkWriteQueue::OpenFile>
ChunkWriteQueue::open_file(File* file) {
  auto itr = m_files.find(file);

  if (itr != m_files.end()) {
    auto open_file = itr->second.lock();

    if (open_file != nullptr)
      return open_file;
  }

  if (m_files.size() >= max_open_files)
    std::erase_if(m_files, [](const auto& f) { return f.second.expired(); });

  if (m_files.size() >= max_open_files)
    return nullptr;

  if (!file->prepare(false, MemoryChunk::prot_read | MemoryChunk::prot_write, 0))
    return nullptr;

  if (!writes_through_page_cache(file->file_descriptor()))
    return nullptr;

  int fd = ::fcntl(file->file_descriptor(), F_DUPFD_CLOEXEC, 0);

  if (fd == -1)
    return nullptr;

  auto open_file = std::make_shared<OpenFile>(fd);

  m_files[file] = open_file;
  return open_file;
}

bool
ChunkWriteQueue::has_thread_for_request() {
  {
    auto lock = std::scoped_lock(m_mutex);

    if (m_waiting_requests.size() < m_idle_thread_count)
      return true;
  }

  if (m_threads.size() < max_thread_count) {
    try {
      m_threads.emplace_back([this] { write_requests(); });
    } catch (const std::system_error&) {
      // The threads already running write it.
    }
  }

  return !m_threads.empty();
}

void
ChunkWriteQueue::write_requests() {
#if defined(HAS_PTHREAD_SETNAME_NP_DARWIN)
  pthread_setname_np("rtorrent-write");
#elif defined(HAS_PTHREAD_SETNAME_NP_GENERIC)
  pthread_setname_np(pthread_self(), "rtorrent-write");
#endif

  auto lock = std::unique_lock(m_mutex);

  while (true) {
    m_idle_thread_count++;
    m_request_added.wait(lock, [this] { return m_is_stopping || !m_waiting_requests.empty(); });
    m_idle_thread_count--;

    if (m_is_stopping)
      return;

    auto request = std::move(m_waiting_requests.front());
    m_waiting_requests.pop_front();

    lock.unlock();

    // The main thread drops the files, so that it need not open them again for every block it adds meanwhile.
    request->error = write_segments(request->segments);
    request->data.reset();

    lock.lock();

    m_bytes -= request->length;

    // Added before the disk thread is let go, so that has_error() is true once the hash is known.
    auto* writes = request->writes;
    m_written_requests.push_back(std::move(request));

    if (!std::exchange(m_is_callback_pending, true))
      main_thread::callback([this] { process_written(); });

    if (--writes->blocks_left == 0)
      m_chunk_written.notify_all();
  }
}

int
ChunkWriteQueue::write_segments(const std::vector<Segment>& segments) {
  for (const auto& segment : segments) {
    size_t written = 0;

    while (written != segment.length) {
      auto result = ::pwrite(segment.file->fd, segment.data + written, segment.length - written, segment.file_offset + written);

      if (result == -1 && errno == EINTR)
        continue;

      if (result <= 0)
        return result == 0 ? ENOSPC : errno;

      written += result;
    }
  }

  return 0;
}

void
ChunkWriteQueue::process_written() {
  std::vector<request_ptr> written;

  {
    auto lock = std::scoped_lock(m_mutex);
    written.swap(m_written_requests);
    m_is_callback_pending = false;
  }

  for (auto& request : written)
    if (request->error != 0)
      m_errors.emplace(request->chunk_list, request->error);

  for (auto& request : written)
    release_if_written(request->node);

  report_errors();
  resume_readers();
}

void
ChunkWriteQueue::release_if_written(const ChunkListNode* node) {
  auto itr = m_chunks.find(node);

  if (itr == m_chunks.end())
    return;

  decltype(m_chunks)::node_type written;

  {
    auto lock = std::scoped_lock(m_mutex);

    if (itr->second.blocks_left != 0)
      return;

    written = m_chunks.extract(itr);
  }

  written.mapped().chunk_list->release(&written.mapped().handle, ChunkList::release_default);
}

// The slot closes the download, which calls remove().
void
ChunkWriteQueue::report_errors() {
  while (!m_errors.empty()) {
    auto [chunk_list, error] = *m_errors.begin();

    m_errors.erase(m_errors.begin());
    chunk_list->slot_storage_error()("Could not write a block: " + std::string(std::strerror(error)));
  }
}

void
ChunkWriteQueue::resume_readers() {
  if (m_bytes > resume_bytes || m_readers.empty())
    return;

  auto readers = std::move(m_readers);
  m_readers.clear();

  for (auto& reader : readers)
    reader.second();
}

} // namespace torrent

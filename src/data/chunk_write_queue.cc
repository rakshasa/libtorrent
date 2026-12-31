#include "config.h"

#include "data/chunk_write_queue.h"

#include <algorithm>
#include <cassert>
#include <cerrno>
#include <cstring>
#include <fcntl.h>

#ifdef __linux__
#include <linux/magic.h>
#include <sys/vfs.h>
#endif

#include "data/chunk_list.h"
#include "torrent/data/file.h"

namespace torrent {

namespace {

// A write has to change the very pages that are mapped.
//
// OpenZFS keeps a second copy of mapped pages, and before its commit f87f235903 a write could leave
// wrong bytes in a page that another thread was reading in. Network file systems may write past the
// page cache.
bool
is_supported_file_system([[maybe_unused]] int fd) {
#ifdef __linux__
  constexpr uint32_t xfs_magic = 0x58465342; // Missing in older kernel headers.

  struct statfs stat{};

  if (::fstatfs(fd, &stat) == -1)
    return false;

  switch (static_cast<uint32_t>(stat.f_type)) {
  case BTRFS_SUPER_MAGIC:
  case EXT4_SUPER_MAGIC:
  case F2FS_SUPER_MAGIC:
  case TMPFS_MAGIC:
  case xfs_magic:
    return true;
  default:
    return false;
  }
#else
  return false;
#endif
}

} // namespace

ChunkWriteQueue::ChunkWriteQueue()
  : m_pool("rtorrent-write", max_threads) {
}

ChunkWriteQueue::~ChunkWriteQueue() {
  assert(m_chunks.empty() && "ChunkWriteQueue::~ChunkWriteQueue() called with chunks that are not released.");
}

bool
ChunkWriteQueue::push(ChunkList* chunk_list, const ChunkHandle& handle, uint32_t offset, data_ptr& data, uint32_t length) {
  ChunkWriteTask::part_list parts;

  if (!add_parts(parts, handle.chunk(), offset, length))
    return false;

  auto* node = handle.object();
  auto  task = std::make_shared<ChunkWriteTask>(this, node, std::move(parts), std::move(data), length);

  if (!m_pool.add_task(task)) {
    data = task->take_data();
    return false;
  }

  auto& writes = m_chunks[node];

  // The caller's handle keeps the chunk mapped, so this one is always valid.
  if (writes.tasks.empty()) {
    writes.chunk_list = chunk_list;
    writes.handle     = chunk_list->get(handle.index(), ChunkList::get_not_hashing | ChunkList::get_writable);
  }

  writes.tasks.push_back(std::move(task));
  m_bytes += length;

  return true;
}

bool
ChunkWriteQueue::call_when_written(const ChunkListNode* node, std::function<void()> slot) {
  auto itr = m_chunks.find(node);

  if (itr == m_chunks.end())
    return false;

  itr->second.slot_written = std::move(slot);
  return true;
}

void
ChunkWriteQueue::remove(ChunkList* chunk_list) {
  std::vector<ChunkWrites> removed;

  for (auto itr = m_chunks.begin(); itr != m_chunks.end(); ) {
    if (itr->second.chunk_list != chunk_list) {
      ++itr;
      continue;
    }

    removed.push_back(std::move(itr->second));
    itr = m_chunks.erase(itr);
  }

  // Take all of them out of the pool before waiting, so that no more writes are started.
  for (auto& writes : removed) {
    for (auto& task : writes.tasks)
      m_pool.cancel_task(task);
  }

  for (auto& writes : removed) {
    for (auto& task : writes.tasks) {
      task->cancel_and_wait();
      m_bytes -= task->length();
    }

    chunk_list->release(&writes.handle, ChunkList::release_default);
  }

  resume_readers();
}

void
ChunkWriteQueue::add_reader(void* reader, std::function<void()> slot) {
  m_readers.emplace_back(reader, std::move(slot));
}

void
ChunkWriteQueue::remove_reader(void* reader) {
  std::erase_if(m_readers, [reader](const auto& r) { return r.first == reader; });
}

// Returns false if any part of the block has to be written through the map.
bool
ChunkWriteQueue::add_parts(ChunkWriteTask::part_list& parts, Chunk* chunk, uint32_t offset, uint32_t length) {
  uint32_t data_offset{};

  for (auto part = chunk->at_position(offset); data_offset != length; ++part) {
    uint32_t position    = offset + data_offset;
    uint32_t part_length = std::min(length - data_offset, part->remaining_from(position));

    if (part->file() == nullptr)
      return false;

    if (!part->file()->is_padding()) {
      auto file = open_file(part->file());

      if (file == nullptr)
        return false;

      parts.push_back({std::move(file), part->file_offset() + (position - part->position()), data_offset, part_length});
    }

    data_offset += part_length;
  }

  return true;
}

std::shared_ptr<ChunkWriteFile>
ChunkWriteQueue::open_file(File* file) {
  if (auto open_file = m_files[file].lock(); open_file != nullptr)
    return open_file;

  std::erase_if(m_files, [](const auto& f) { return f.second.expired(); });

  if (m_files.size() >= max_open_files)
    return nullptr;

  if (!file->prepare(false, MemoryChunk::prot_read | MemoryChunk::prot_write, 0))
    return nullptr;

  if (!is_supported_file_system(file->file_descriptor()))
    return nullptr;

  int fd = ::fcntl(file->file_descriptor(), F_DUPFD_CLOEXEC, 0);

  if (fd == -1)
    return nullptr;

  auto open_file = std::make_shared<ChunkWriteFile>(fd);

  m_files[file] = open_file;
  return open_file;
}

void
ChunkWriteQueue::receive_written(ChunkWriteTask* task) {
  auto  itr        = m_chunks.find(task->node());
  auto* chunk_list = itr->second.chunk_list;

  if (task->error() != 0) {
    remove(chunk_list);
    chunk_list->slot_storage_error()("Could not write a block: " + std::string(std::strerror(task->error())));
    return;
  }

  m_bytes -= task->length();
  std::erase_if(itr->second.tasks, [task](const auto& t) { return t.get() == task; });

  if (itr->second.tasks.empty()) {
    auto writes = std::move(itr->second);
    m_chunks.erase(itr);

    if (writes.slot_written)
      writes.slot_written();

    chunk_list->release(&writes.handle, ChunkList::release_default);
  }

  resume_readers();
}

void
ChunkWriteQueue::resume_readers() {
  if (m_bytes > resume_bytes)
    return;

  auto readers = std::move(m_readers);
  m_readers.clear();

  for (auto& reader : readers)
    reader.second();
}

} // namespace torrent

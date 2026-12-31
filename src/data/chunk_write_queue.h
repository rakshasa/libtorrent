#ifndef LIBTORRENT_DATA_CHUNK_WRITE_QUEUE_H
#define LIBTORRENT_DATA_CHUNK_WRITE_QUEUE_H

#include <functional>
#include <map>
#include <memory>
#include <utility>
#include <vector>

#include "data/chunk_handle.h"
#include "data/chunk_write_task.h"
#include "torrent/system/thread_pool.h"

namespace torrent {

class Chunk;
class ChunkList;
class File;

// Writes received blocks to the files with pwrite() on a thread pool, for the main thread.
//
// Changing a page of a mapped file waits while the kernel sends that page to a disk that needs
// stable pages. Only file systems that keep one copy of a page for writes and maps are supported.
//
// The chunk stays mapped and writable until its blocks are written.
class ChunkWriteQueue {
public:
  using data_ptr = ChunkWriteTask::data_ptr;

  static constexpr size_t max_threads    = 4;
  static constexpr size_t max_open_files = 32;

  // Connections stop reading blocks at 'max_bytes' and start again at 'resume_bytes'.
  static constexpr size_t max_bytes      = 64 << 20;
  static constexpr size_t resume_bytes   = 48 << 20;

  ChunkWriteQueue();
  ~ChunkWriteQueue();

  size_t              bytes() const;
  bool                is_full() const;

  // Takes the data, or returns false and leaves it with the caller if it can't be written here.
  bool                push(ChunkList* chunk_list, const ChunkHandle& handle, uint32_t offset, data_ptr& data, uint32_t length);

  // Returns false if no blocks of the chunk are left to write, else calls the slot once they are written.
  bool                call_when_written(const ChunkListNode* node, std::function<void()> slot);

  // Drops the blocks of a download, and waits for the ones that are being written.
  void                remove(ChunkList* chunk_list);

  // Calls the slot once, when there is room again.
  void                add_reader(void* reader, std::function<void()> slot);
  void                remove_reader(void* reader);

private:
  friend class ChunkWriteTask;

  struct ChunkWrites {
    ChunkList*                                   chunk_list;
    ChunkHandle                                  handle;
    std::vector<std::shared_ptr<ChunkWriteTask>> tasks;
    std::function<void()>                        slot_written;
  };

  ChunkWriteQueue(const ChunkWriteQueue&) = delete;
  ChunkWriteQueue& operator=(const ChunkWriteQueue&) = delete;

  bool                add_parts(ChunkWriteTask::part_list& parts, Chunk* chunk, uint32_t offset, uint32_t length);
  auto                open_file(File* file) -> std::shared_ptr<ChunkWriteFile>;

  void                receive_written(ChunkWriteTask* task);
  void                resume_readers();

  size_t                                               m_bytes{};
  std::map<const ChunkListNode*, ChunkWrites>          m_chunks;
  std::map<File*, std::weak_ptr<ChunkWriteFile>>       m_files;
  std::vector<std::pair<void*, std::function<void()>>> m_readers;

  // The threads are stopped before the rest is destroyed.
  system::ThreadPool                                   m_pool;
};

inline size_t ChunkWriteQueue::bytes() const   { return m_bytes; }
inline bool   ChunkWriteQueue::is_full() const { return m_bytes >= max_bytes; }

} // namespace torrent

#endif // LIBTORRENT_DATA_CHUNK_WRITE_QUEUE_H

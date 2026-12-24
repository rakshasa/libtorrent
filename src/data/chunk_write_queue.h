#ifndef LIBTORRENT_DATA_CHUNK_WRITE_QUEUE_H
#define LIBTORRENT_DATA_CHUNK_WRITE_QUEUE_H

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include "data/chunk_handle.h"

namespace torrent {

class Chunk;
class ChunkList;
class ChunkListNode;
class File;

// Writes received blocks to their files in threads of its own.
//
// Changing a mapped page that is being written to the disk waits for that write on devices that need
// stable pages, and the main thread must not wait for the disk.
//
// Only takes blocks for the file systems of Linux that keep one copy of a page for writes and maps.
//
// The chunk of a waiting block stays mapped and writable until the block is written. All the public
// member functions but wait_until_written() are called from the main thread.

class ChunkWriteQueue {
public:
  using data_ptr  = std::unique_ptr<char[]>;
  using slot_void = std::function<void()>;

  static constexpr size_t max_thread_count = 4;
  static constexpr size_t max_open_files   = 32;

  // Connections stop reading blocks at 'max_bytes' and start again at 'resume_bytes'.
  static constexpr size_t max_bytes        = size_t{64} << 20;
  static constexpr size_t resume_bytes     = size_t{48} << 20;

  ChunkWriteQueue() = default;
  ~ChunkWriteQueue();

  ChunkWriteQueue(const ChunkWriteQueue&) = delete;
  ChunkWriteQueue& operator=(const ChunkWriteQueue&) = delete;

  // Blocks that are written count no longer, even before the main thread has looked at them.
  size_t              bytes() const   { return m_bytes; }
  bool                is_full() const { return m_bytes >= max_bytes; }

  // Takes the data, or returns false and leaves it with the caller if the block cannot be written here.
  bool                push(ChunkList* chunk_list, const ChunkHandle& handle, uint32_t offset, data_ptr& data, uint32_t length);

  // Drops the waiting blocks of the chunk list and releases its chunks.
  void                remove(ChunkList* chunk_list);

  // True from a failed write until the main thread has reported it, thus the chunk list's failed
  // hashes say nothing about the peers.
  bool                has_error(const ChunkList* chunk_list);

  // The slot is called once, when the queue has room again.
  void                add_reader(void* reader, slot_void slot);
  void                remove_reader(void* reader);

  // Called from the disk thread before it hashes the chunk.
  void                wait_until_written(const ChunkListNode* node);

private:
  struct OpenFile;

  struct Segment {
    std::shared_ptr<OpenFile> file;
    uint64_t                  file_offset;
    const char*               data;
    size_t                    length;
  };

  struct ChunkWrites {
    ChunkList*   chunk_list;
    ChunkHandle  handle;
    uint32_t     blocks_left;
  };

  // The chunk is released with the first processed request that finds no blocks left, thus only
  // 'chunk_list' and 'node' are valid once the request is written.
  struct Request {
    ChunkList*           chunk_list;
    const ChunkListNode* node;
    ChunkWrites*         writes;
    data_ptr             data;
    uint32_t             length;
    std::vector<Segment> segments;
    int                  error{};
  };

  using request_ptr = std::unique_ptr<Request>;

  bool                      add_segments(Request* request, Chunk* chunk, uint32_t offset, const char* data, uint32_t length);
  std::shared_ptr<OpenFile> open_file(File* file);

  bool                      has_thread_for_request();
  void                      write_requests();
  static int                write_segments(const std::vector<Segment>& segments);

  void                      process_written();
  void                      release_if_written(const ChunkListNode* node);
  void                      report_errors();
  void                      resume_readers();

  std::atomic<size_t>                              m_bytes{};

  // Only used by the main thread.
  std::map<File*, std::weak_ptr<OpenFile>>         m_files;
  std::map<ChunkList*, int>                        m_errors;
  std::vector<std::pair<void*, slot_void>>         m_readers;
  std::vector<std::thread>                         m_threads;

  std::mutex                                       m_mutex;
  std::condition_variable                          m_request_added;
  std::condition_variable                          m_chunk_written;

  // Guarded by the mutex, the main thread is the only one to add and erase chunks.
  std::deque<request_ptr>                          m_waiting_requests;
  std::vector<request_ptr>                         m_written_requests;
  std::map<const ChunkListNode*, ChunkWrites>      m_chunks;
  size_t                                           m_idle_thread_count{};
  bool                                             m_is_callback_pending{};
  bool                                             m_is_stopping{};
};

} // namespace torrent

#endif

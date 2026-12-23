// Reads parts of mapped chunks from the disk on a few threads of its own.
//
// Sending a block straight from a mapped chunk makes the thread that serves every peer wait in a
// page fault whenever the block isn't in memory. The upload path asks this queue to bring the
// blocks into memory first and sends them when the queue reports that they are there.
//
// All the public member functions are called from the main thread, and so is slot_finished.

#ifndef LIBTORRENT_DATA_CHUNK_READ_QUEUE_H
#define LIBTORRENT_DATA_CHUNK_READ_QUEUE_H

#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include "data/chunk.h"

namespace torrent {

class ChunkReadRequest {
public:
  using memory_range = Chunk::data_type;

  ChunkReadRequest(std::vector<memory_range> memory_ranges, std::function<void()> slot_finished);

  bool                is_finished() const;

private:
  friend class ChunkReadQueue;

  const std::vector<memory_range> m_memory_ranges;

  // Only the main thread uses these.
  std::function<void()>           m_slot_finished;
  bool                            m_is_finished{};
};

class ChunkReadQueue {
public:
  using request_ptr = std::shared_ptr<ChunkReadRequest>;

  // Enough for a hard disk to order the reads of several peers, few enough to cost nothing.
  static constexpr size_t max_thread_count = 8;

  ChunkReadQueue() = default;
  ~ChunkReadQueue();

  size_t              waiting_request_count();
  size_t              thread_count() const;

  // Returns nullptr if no thread could be started, the caller then has to do without the read.
  request_ptr         read(Chunk* chunk, uint32_t position, uint32_t length, std::function<void()> slot_finished);

  // The slot is not called after this. A read that has already started is left to finish on its
  // own, the chunk may be unmapped in the meantime.
  void                cancel(const request_ptr& request);

  void                stop_threads();

private:
  ChunkReadQueue(const ChunkReadQueue&) = delete;
  ChunkReadQueue& operator=(const ChunkReadQueue&) = delete;

  void                start_thread_if_needed();
  void                run_read_thread();

  std::vector<std::thread> m_threads;

  std::mutex               m_mutex;
  std::condition_variable  m_request_added;

  // Guarded by m_mutex.
  std::deque<request_ptr>  m_waiting_requests;
  size_t                   m_idle_thread_count{};
  bool                     m_is_stopping{};
};

inline
ChunkReadRequest::ChunkReadRequest(std::vector<memory_range> memory_ranges, std::function<void()> slot_finished)
  : m_memory_ranges(std::move(memory_ranges)),
    m_slot_finished(std::move(slot_finished)) {
}

inline bool   ChunkReadRequest::is_finished() const { return m_is_finished; }

inline size_t ChunkReadQueue::thread_count() const  { return m_threads.size(); }

} // namespace torrent

#endif // LIBTORRENT_DATA_CHUNK_READ_QUEUE_H

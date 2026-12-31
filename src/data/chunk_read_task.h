#ifndef LIBTORRENT_DATA_CHUNK_READ_TASK_H
#define LIBTORRENT_DATA_CHUNK_READ_TASK_H

#include <functional>
#include <memory>
#include <vector>

#include "data/chunk.h"
#include "torrent/system/thread_pool.h"

namespace torrent {

// Requests readahead for the mapped file ranges of one upload, waits for them where
// MADV_POPULATE_READ is available, and then calls the slot in the main thread.
//
// Only run_task() is called in a thread of the pool. It reads m_memory_ranges, which never change,
// and queues receive_finished() on the main thread. Everything else belongs to the main thread.
//
// Cancelling can unmap the ranges while they are being read, so never dereference them.
class ChunkReadTask : public system::PoolTask, public std::enable_shared_from_this<ChunkReadTask> {
public:
  ChunkReadTask(Chunk* chunk, uint32_t position, uint32_t length, std::function<void()> slot_finished);

  bool                is_finished() const;

  // Does not wait for the read. The slot is not called after this, even if the read is done.
  void                cancel();

protected:
  void                run_task() override;

private:
  void                receive_finished();

  const std::vector<MemoryChunk> m_memory_ranges;
  const std::function<void()>    m_slot_finished;

  bool                           m_is_cancelled{};
  bool                           m_is_finished{};
};

inline bool ChunkReadTask::is_finished() const { return m_is_finished; }
inline void ChunkReadTask::cancel()            { m_is_cancelled = true; }

} // namespace torrent

#endif // LIBTORRENT_DATA_CHUNK_READ_TASK_H

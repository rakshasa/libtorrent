#ifndef LIBTORRENT_DATA_CHUNK_READ_TASK_H
#define LIBTORRENT_DATA_CHUNK_READ_TASK_H

#include <functional>
#include <vector>

#include "data/chunk.h"
#include "torrent/system/thread_pool.h"

namespace torrent {

// A worker requests readahead for the mapped file ranges of one upload and waits where
// MADV_POPULATE_READ is available. Cancellation can unmap the ranges, so never dereference them.
class ChunkReadTask : public system::PoolTask {
public:
  ChunkReadTask(Chunk* chunk, uint32_t position, uint32_t length, std::function<void()> slot_finished);

protected:
  void                run_task() override;
  void                event_finished() override;

private:
  const std::vector<MemoryChunk> m_memory_ranges;
  const std::function<void()>    m_slot_finished;
};

} // namespace torrent

#endif // LIBTORRENT_DATA_CHUNK_READ_TASK_H

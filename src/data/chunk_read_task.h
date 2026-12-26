// Reads a part of a mapped chunk from the disk on a thread of a pool.
//
// Sending a block straight from a mapped chunk makes the thread that serves every peer wait in a
// page fault whenever the block isn't in memory. The upload path has the blocks brought into memory
// first, and sends them when it is told that they are there.

#ifndef LIBTORRENT_DATA_CHUNK_READ_TASK_H
#define LIBTORRENT_DATA_CHUNK_READ_TASK_H

#include <functional>
#include <vector>

#include "data/chunk.h"
#include "torrent/system/thread_pool.h"

namespace torrent {

class ChunkReadTask : public system::PoolTask {
public:
  using slot_void = std::function<void()>;

  ChunkReadTask(Chunk* chunk, uint32_t position, uint32_t length, slot_void slot_finished);

protected:
  // The chunk may have been unmapped if the task was cancelled.
  void                run_task() override;
  void                event_finished() override;

private:
  const std::vector<Chunk::data_type> m_memory_ranges;
  const slot_void                     m_slot_finished;
};

} // namespace torrent

#endif // LIBTORRENT_DATA_CHUNK_READ_TASK_H

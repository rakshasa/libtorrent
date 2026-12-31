#ifndef LIBTORRENT_DATA_CHUNK_READ_TASK_H
#define LIBTORRENT_DATA_CHUNK_READ_TASK_H

#include <atomic>
#include <functional>
#include <vector>

#include "data/chunk.h"
#include "torrent/system/thread_pool.h"

namespace torrent {

// Reads the mapped file ranges of one upload into memory and then calls the slot, both in a thread
// of the pool.
//
// The ranges can be unmapped while they are being read, so never dereference them.
class ChunkReadTask : public system::PoolTask {
public:
  ChunkReadTask(Chunk* chunk, uint32_t position, uint32_t length, std::function<void()> slot_finished);

  bool                is_finished() const;

protected:
  void                run_task() override;

private:
  const std::vector<MemoryChunk> m_memory_ranges;
  const std::function<void()>    m_slot_finished;

  std::atomic<bool>              m_is_finished{};
};

inline bool ChunkReadTask::is_finished() const { return m_is_finished; }

} // namespace torrent

#endif // LIBTORRENT_DATA_CHUNK_READ_TASK_H

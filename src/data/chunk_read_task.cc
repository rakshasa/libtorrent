#include "config.h"

#include "data/chunk_read_task.h"

#include "data/memory_chunk.h"

namespace torrent {

ChunkReadTask::ChunkReadTask(Chunk* chunk, uint32_t position, uint32_t length, std::function<void()> slot_finished)
  : m_memory_ranges(chunk->memory_ranges(position, length)),
    m_slot_finished(std::move(slot_finished)) {
}

void
ChunkReadTask::run_task() {
  if (m_is_cancelled)
    return;

  if constexpr (MemoryChunk::has_advise_read_ahead) {
    for (const auto& range : m_memory_ranges)
      range.advise_read_ahead();
  }

  if constexpr (MemoryChunk::has_populate_read_blocking) {
    for (const auto& range : m_memory_ranges)
      range.populate_read_blocking();
  }

  m_is_finished = true;
  m_slot_finished();
}

} // namespace torrent

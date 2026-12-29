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
  for (const auto& range : m_memory_ranges)
    range.advise_read_ahead();

  for (const auto& range : m_memory_ranges)
    range.populate_read_blocking();
}

void
ChunkReadTask::event_finished() {
  m_slot_finished();
}

} // namespace torrent

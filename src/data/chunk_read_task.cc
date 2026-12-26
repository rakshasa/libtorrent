#include "config.h"

#include "data/chunk_read_task.h"

#include "data/memory_chunk.h"

namespace torrent {

ChunkReadTask::ChunkReadTask(Chunk* chunk, uint32_t position, uint32_t length, slot_void slot_finished)
  : m_memory_ranges(chunk->memory_ranges(position, length)),
    m_slot_finished(std::move(slot_finished)) {
}

void
ChunkReadTask::run_task() {
  for (const auto& [address, length] : m_memory_ranges)
    MemoryChunk::read_into_memory(address, length);
}

void
ChunkReadTask::event_finished() {
  m_slot_finished();
}

} // namespace torrent

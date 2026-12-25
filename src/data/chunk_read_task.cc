#include "config.h"

#include "data/chunk_read_task.h"

#include "data/memory_chunk.h"

namespace torrent {

ChunkReadTask::ChunkReadTask(Chunk* chunk, uint32_t position, uint32_t length, slot_void slot_finished)
  : m_memory_ranges(chunk->memory_ranges(position, length)),
    m_slot_finished(std::move(slot_finished)) {
}

bool
ChunkReadTask::is_read() {
  auto lock = std::scoped_lock(m_mutex);

  return m_is_read;
}

bool
ChunkReadTask::call_when_read(slot_void slot) {
  auto lock = std::scoped_lock(m_mutex);

  if (m_is_read)
    return false;

  m_slot_read = std::move(slot);
  return true;
}

void
ChunkReadTask::run_task() {
  for (const auto& [address, length] : m_memory_ranges)
    MemoryChunk::read_into_memory(address, length);

  slot_void slot;

  {
    auto lock = std::scoped_lock(m_mutex);

    m_is_read = true;
    slot.swap(m_slot_read);
  }

  if (slot)
    slot();
}

void
ChunkReadTask::event_finished() {
  m_slot_finished();
}

} // namespace torrent

#include "config.h"

#include "data/chunk_manager.h"

#include <cassert>
#include <sys/resource.h>

#include "data/chunk_list.h"
#include "torrent/exceptions.h"
#include "torrent/runtime/memory_manager.h"
#include "utils/instrumentation.h"

namespace torrent {

ChunkManager::ChunkManager() = default;
ChunkManager::~ChunkManager() = default;

void
ChunkManager::insert(ChunkList* chunkList) {
  base_type::push_back(chunkList);
  chunkList->set_manager(this);
}

void
ChunkManager::erase(ChunkList* chunkList) {
  if (chunkList->queue_size() != 0)
    throw internal_error("ChunkManager::erase(...) chunkList->queue_size() != 0.");

  auto itr = std::find(base_type::begin(), base_type::end(), chunkList);

  if (itr == base_type::end())
    throw internal_error("ChunkManager::erase(...) itr == base_type::end().");

  std::iter_swap(itr, --base_type::end());
  base_type::pop_back();

  chunkList->set_manager(NULL);
}

bool
ChunkManager::allocate(uint32_t size, int flags) {
  auto memory_usage     = runtime::memory_manager()->memory_usage();
  auto max_memory_usage = runtime::memory_manager()->max_memory_usage();

  if (memory_usage + size > (3 * max_memory_usage) / 4) {
    try_free_memory((1 * max_memory_usage) / 4);

    memory_usage = runtime::memory_manager()->memory_usage();
  }

  if (memory_usage + size > max_memory_usage) {
    if (!(flags & allocate_dont_log))
      instrumentation_update(INSTRUMENTATION_MINCORE_ALLOC_FAILED, 1);

    return false;
  }

  if (!(flags & allocate_dont_log))
    instrumentation_update(INSTRUMENTATION_MINCORE_ALLOCATIONS, size);

  runtime::memory_manager()->account_memory_block(size);

  instrumentation_update(INSTRUMENTATION_MEMORY_CHUNK_COUNT, 1);
  instrumentation_update(INSTRUMENTATION_MEMORY_CHUNK_USAGE, size);

  return true;
}

void
ChunkManager::deallocate(uint32_t size, int flags) {
  if (!(flags & allocate_dont_log)) {
    if (flags & allocate_revert_log)
      instrumentation_update(INSTRUMENTATION_MINCORE_ALLOCATIONS, -size);
    else
      instrumentation_update(INSTRUMENTATION_MINCORE_DEALLOCATIONS, size);
  }

  runtime::memory_manager()->release_memory_block(size);

  instrumentation_update(INSTRUMENTATION_MEMORY_CHUNK_COUNT, -1);
  instrumentation_update(INSTRUMENTATION_MEMORY_CHUNK_USAGE, -static_cast<int64_t>(size));
}

void
ChunkManager::try_free_memory(uint64_t size) {
  // Ensure that we don't call this function too often when futile as it might be somewhat
  // expensive.
  //
  // Note that it won't be able to free chunks that are scheduled for hash checking, so a too low
  // max memory setting will give problem at high transfer speed.
  //
  // Only a try that fell short makes the next one wait, and not for longer than it takes the sync
  // queue to grow by a part worth the call. A fast download fills all the memory in a second or two.

  auto memory_manager = runtime::memory_manager();

  if (m_last_futile_try + 10s > this_thread::cached_seconds() &&
      memory_manager->sync_queue_memory_usage() < m_futile_sync_queue + size / 4)
    return;

  auto memory_usage = memory_manager->memory_usage();
  auto target       = memory_usage - std::min(size, memory_usage);

  sync_all(0, target);

  if (memory_manager->memory_usage() <= target) {
    m_last_futile_try = 0s;
    return;
  }

  m_last_futile_try   = this_thread::cached_seconds();
  m_futile_sync_queue = memory_manager->sync_queue_memory_usage();
}

bool
ChunkManager::is_memory_short() const {
  auto memory_manager = runtime::memory_manager();

  return memory_manager->memory_usage() > memory_manager->sync_queue_memory_usage() + memory_manager->max_memory_usage() / 2;
}

void
ChunkManager::periodic_sync() {
  sync_all(ChunkList::sync_use_timeout, 0);

  // The queue is empty or nearly so, what the last futile try left in it says nothing any more.
  m_last_futile_try = 0s;
}

void
ChunkManager::sync_all(int flags, uint64_t target) {
  if (empty())
    return;

  // Start from the next entry so that we don't end up repeatedly syncing the same torrents.
  m_last_freed_index = (m_last_freed_index % base_type::size()) + 1;

  auto itr = base_type::begin() + m_last_freed_index;

  ChunkList::cache_list cache;

  while (true) {
    if (itr == base_type::end())
      itr = base_type::begin();

    (*itr)->sync_chunks(cache, static_cast<ChunkList::sync_flags>(flags));

    if (++itr == base_type::begin() + m_last_freed_index)
      break;

    if (runtime::memory_manager()->memory_usage() < target)
      break;
  }

  m_last_freed_index = itr - begin();
}

} // namespace torrent

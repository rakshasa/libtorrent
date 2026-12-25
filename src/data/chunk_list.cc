#include "config.h"

#include "chunk_list.h"

#include "data/chunk.h"
#include "data/chunk_manager.h"
#include "download/download_context.h"
#include "torrent/exceptions.h"
#include "torrent/data/download_data.h"
#include "torrent/runtime/memory_manager.h"
#include "torrent/utils/log.h"
#include "utils/instrumentation.h"

#define LT_LOG_DEBUG(log_fmt, ...)                                        \
  lt_log_print_hash(LOG_STORAGE_DEBUG, m_data->hash(), "chunk_list : " log_fmt, __VA_ARGS__);
#define LT_LOG_EVENTS(log_fmt, ...)                                       \
  lt_log_print_hash(LOG_STORAGE_EVENTS, m_data->hash(), "chunk_list : " log_fmt, __VA_ARGS__);

namespace torrent {

void
ChunkList::register_events(download::DownloadContext* context) {
  context->do_close.emplace_back([this] {
      sync_chunks_no_cache(sync_all | sync_force | sync_sloppy | sync_ignore_error);
    });
}

struct chunk_list_earliest_modified {
  void operator () (ChunkListNode* node) {
    if (node->time_modified() < m_time && node->time_modified() != 0us)
      m_time = node->time_modified();
  }

  std::chrono::microseconds m_time{this_thread::cached_time()};
};

inline bool
ChunkList::is_queued(ChunkListNode* node) {
  return std::find(m_queue.begin(), m_queue.end(), node) != m_queue.end();
}

void
ChunkList::resize(size_type to_size) {
  LT_LOG_EVENTS("resize : from:%zu to:%u.", size(), to_size);

  if (!empty())
    throw internal_error("ChunkList::resize(...) called on an non-empty object.");

  base_type::resize(to_size);

  uint32_t index = 0;

  for (auto& chunk : *this) {
    chunk.set_index(index);
    ++index;
  }
}

void
ChunkList::clear() {
  LT_LOG_EVENTS("clear", 0);

  // Don't do any sync'ing as whomever decided to shut down really
  // doesn't care, so just de-reference all chunks in queue.
  for (auto chunk : m_queue) {
    if (chunk->references() != 1 || chunk->writable() != 1)
      throw internal_error("ChunkList::clear() called but a node in the queue is still referenced.");

    chunk->dec_rw();
    clear_chunk(chunk, release_default);
  }

  if (!m_queue.empty()) {
    runtime::memory_manager()->release_sync_queue(m_queue.size(), m_chunk_size);
    m_queue.clear();
  }

  if (std::any_of(begin(), end(), std::mem_fn(&ChunkListNode::chunk)))
    throw internal_error("ChunkList::clear() called but a node with a valid chunk was found.");

  if (std::any_of(begin(), end(), std::mem_fn(&ChunkListNode::references)))
    throw internal_error("ChunkList::clear() called but a node with references != 0 was found.");

  if (std::any_of(begin(), end(), std::mem_fn(&ChunkListNode::writable)))
    throw internal_error("ChunkList::clear() called but a node with writable != 0 was found.");

  if (std::any_of(begin(), end(), std::mem_fn(&ChunkListNode::blocking)))
    throw internal_error("ChunkList::clear() called but a node with blocking != 0 was found.");

  base_type::clear();
}

ChunkHandle
ChunkList::get(size_type index, get_flags flags) {
  LT_LOG_DEBUG("get : index:%" PRIu32 " flags:%#x.", index, flags);

  errno = 0;

  ChunkListNode* node = &base_type::at(index);

  int allocate_flags = (flags & get_dont_log) ? ChunkManager::allocate_dont_log : 0;
  int prot_flags = MemoryChunk::prot_read | ((flags & get_writable) ? MemoryChunk::prot_write : 0);

  if (!node->is_valid()) {
    if (!m_manager->allocate(m_chunk_size, allocate_flags)) {
      LT_LOG_DEBUG("could not allocate : memory:%" PRIu64 " block:%" PRIu32 ".",
                  runtime::memory_manager()->memory_usage(), runtime::memory_manager()->memory_block_count());

      return ChunkHandle::from_error(ENOMEM);
    }

    Chunk* chunk;

    if ((flags & get_hashing))
      chunk = m_slot_create_hashing_chunk(index, prot_flags);
    else if (flags & get_not_hashing)
      chunk = m_slot_create_chunk(index, prot_flags);
    else
      throw internal_error("ChunkList::get(...) called with get_hashing and get_not_hashing flags set.");

    if (chunk == nullptr) {
      int err = errno;

      LT_LOG_DEBUG("could not create : memory:%" PRIu64 " block:%" PRIu32 " errno:%i errmsg:%s.",
                  runtime::memory_manager()->memory_usage(), runtime::memory_manager()->memory_block_count(),
                  err, std::strerror(err));

      m_manager->deallocate(m_chunk_size, allocate_flags | ChunkManager::allocate_revert_log);
      return ChunkHandle::from_error(err);
    }

    node->set_chunk(chunk);
    node->set_time_modified(0us);

  } else if (flags & get_writable && !node->chunk()->is_writable()) {
    if (node->blocking() != 0) {
      if ((flags & get_nonblock))
        return ChunkHandle::from_error(EAGAIN);

      throw internal_error("No support yet for getting write permission for blocked chunk.");
    }

    Chunk* chunk = m_slot_create_chunk(index, prot_flags);

    if (chunk == nullptr)
      return ChunkHandle::from_error(errno);

    delete node->chunk();

    node->set_chunk(chunk);
    node->set_time_modified(0us);
  }

  node->inc_references();

  if (flags & get_writable) {
    node->inc_writable();

    // Make sure that periodic syncing uses async on any subsequent
    // changes even if it was triggered before this get.
    node->set_sync_triggered(false);
  }

  if (flags & get_blocking) {
    node->inc_blocking();
  }

  return ChunkHandle(node, flags & get_writable, flags & get_blocking);
}

// The chunks in 'm_queue' have been modified and need to be synced
// when appropriate. Hopefully keeping the chunks mmap'ed for a while
// will allow us to schedule writes at more resonable intervals.

void
ChunkList::release(ChunkHandle* handle, release_flags flags) {
  if (!handle->is_valid())
    throw internal_error("ChunkList::release(...) received an invalid handle.");

  if (handle->object() < &*begin() || handle->object() >= &*end())
    throw internal_error("ChunkList::release(...) received an unknown handle.");

  LT_LOG_DEBUG("release : index:%" PRIu32 " flags:%#x.", handle->index(), flags);

  if (handle->object()->references() <= 0 ||
      (handle->is_writable() && handle->object()->writable() <= 0) ||
      (handle->is_blocking() && handle->object()->blocking() <= 0))
    throw internal_error("ChunkList::release(...) received a node with bad reference count.");

  if (handle->is_blocking()) {
    handle->object()->dec_blocking();
  }

  if (handle->is_writable()) {

    if (handle->object()->writable() == 1) {
      if (is_queued(handle->object()))
        throw internal_error("ChunkList::release(...) tried to queue an already queued chunk.");

      // Only add those that have a modification time set?
      //
      // Only chunks that are not already in the queue will execute
      // this branch.
      m_queue.push_back(handle->object());

      runtime::memory_manager()->account_sync_queue(m_chunk_size);

    } else {
      handle->object()->dec_rw();
    }

  } else {
    if (handle->object()->dec_references() == 0) {
      if (is_queued(handle->object()))
        throw internal_error("ChunkList::release(...) tried to unmap a queued chunk.");

      clear_chunk(handle->object(), flags);
    }
  }

  handle->clear();
}

void
ChunkList::clear_chunk(ChunkListNode* node, release_flags flags) {
  if (!node->is_valid())
    throw internal_error("ChunkList::clear_chunk(...) !node->is_valid().");

  delete node->chunk();
  node->set_chunk(NULL);

  m_manager->deallocate(m_chunk_size, (flags & release_dont_log) ? ChunkManager::allocate_dont_log : 0);
}

inline bool
ChunkList::sync_chunk(ChunkListNode* node, std::pair<int,bool> options) {
  if (node->references() <= 0 || node->writable() <= 0)
    throw internal_error("ChunkList::sync_chunk(...) got a node with invalid reference count.");

  if (!node->chunk()->sync(options.first))
    return false;

  node->set_sync_triggered(true);

  // When returning here we're not properly deallocating the piece.
  //
  // Only release the chunk after a blocking sync.
  if (!options.second)
    return true;

  node->dec_rw();

  if (node->references() == 0)
    clear_chunk(node, release_default);

  return true;
}

uint32_t
ChunkList::sync_chunks(cache_list& cache, sync_flags flags) {
  LT_LOG_DEBUG("sync chunks : flags:%#x.", flags);

  if (m_queue.empty())
    return 0;

  Queue::iterator split;

  if ((flags & sync_all))
    split = m_queue.begin();
  else
    split = std::stable_partition(m_queue.begin(), m_queue.end(), [](ChunkListNode* n) {
      return 1 != n->writable();
    });

  // Allow a flag that does more culling, so that we only get large
  // continous sections.
  //
  // How does this interact with timers, should be make it so that
  // only areas with timers are (preferably) synced?

  std::sort(split, m_queue.end());

  // If we got enough diskspace and have not requested safe syncing,
  // then sync all chunks with MS_ASYNC.
  if (!(flags & (sync_safe | sync_sloppy))) {
    if (runtime::memory_manager()->safe_sync())
      flags = flags | sync_safe;
    else if (m_slot_free_diskspace(cache) <= runtime::memory_manager()->sync_safe_free_diskspace())
      flags = flags | sync_safe;
    else
      flags = flags | sync_force;
  }

  // TODO: This won't trigger for default sync_force.
  if ((flags & sync_use_timeout) && !(flags & sync_force))
    split = partition_optimize(split, m_queue.end(), 50, 5, false);

  uint32_t failed = 0;

  for (auto itr = split, last = m_queue.end(); itr != last; ++itr) {

    // We can easily skip pieces by swap_iter, so there should be no
    // problem being selective about the ranges we sync.

    // Use a function for checking the next few chunks and see how far
    // we want to sync. When we want to sync everything use end. Call
    // before the loop, or add a check.

    // if we don't want to sync, swap and break.

    std::pair<int,bool> options = sync_options(*itr, flags);

    if (!sync_chunk(*itr, options)) {
      std::iter_swap(itr, split++);

      failed++;
      continue;
    }

    if (!options.second)
      std::iter_swap(itr, split++);
  }

  if (lt_log_is_valid(LOG_INSTRUMENTATION_MINCORE)) {
    instrumentation_update(INSTRUMENTATION_MINCORE_SYNC_SUCCESS, std::distance(split, m_queue.end()));
    instrumentation_update(INSTRUMENTATION_MINCORE_SYNC_FAILED, failed);
    instrumentation_update(INSTRUMENTATION_MINCORE_SYNC_NOT_SYNCED, std::distance(m_queue.begin(), split));
    instrumentation_update(INSTRUMENTATION_MINCORE_SYNC_NOT_DEALLOCATED, std::count_if(split, m_queue.end(), std::mem_fn(&ChunkListNode::is_valid)));
  }

  runtime::memory_manager()->release_sync_queue(std::distance(split, m_queue.end()), m_chunk_size);

  m_queue.erase(split, m_queue.end());

  // The caller must either make sure that it is safe to close the
  // download or set the sync_ignore_error flag.
  if (failed && !(flags & sync_ignore_error))
    m_slot_storage_error("Could not sync chunk: " + std::string(std::strerror(errno)));

  return failed;
}

uint32_t
ChunkList::sync_chunks_no_cache(sync_flags flags) {
  cache_list cache;
  return sync_chunks(cache, flags);
}

std::pair<int, bool>
ChunkList::sync_options(ChunkListNode* node, sync_flags flags) {
  if ((flags & sync_force)) {
    if ((flags & sync_safe))
      return std::make_pair(MemoryChunk::sync_sync, true);
    else
      return std::make_pair(MemoryChunk::sync_async, true);

  } else if ((flags & sync_safe)) {
    if (node->sync_triggered())
      return std::make_pair(MemoryChunk::sync_sync, true);
    else
      return std::make_pair(MemoryChunk::sync_async, false);

  } else {
    return std::make_pair(MemoryChunk::sync_async, true);
  }
}

// Using a rather simple algorithm for now. This should really be more
// robust against holes withing otherwise compact ranges and take into
// consideration chunk size.
ChunkList::Queue::iterator
ChunkList::seek_range(Queue::iterator first, Queue::iterator last) {
  uint32_t prevIndex = (*first)->index();

  while (++first != last) {
    if ((*first)->index() - prevIndex > 5)
      break;

    prevIndex = (*first)->index();
  }

  return first;
}

inline bool
ChunkList::check_node(ChunkListNode* node) {
  return
    node->time_modified() != 0us &&
    node->time_modified() + runtime::memory_manager()->timeout_sync() < this_thread::cached_time();
}

// Optimize the selection of chunks to sync. Continuous regions are
// preferred, while if too fragmented or if too few chunks are
// available it skips syncing of all chunks.

ChunkList::Queue::iterator
ChunkList::partition_optimize(Queue::iterator first, Queue::iterator last, int weight, int maxDistance, bool dontSkip) {
  for (auto itr = first; itr != last;) {
    auto range = seek_range(itr, last);

    bool required = std::any_of(itr, range, [this](auto wrapper) { return check_node(wrapper); });
    dontSkip = dontSkip || required;

    if (!required && std::distance(itr, range) < maxDistance) {
      // Don't sync this range.
      unsigned int l = std::min(range - itr, itr - first);
      std::swap_ranges(first, first + l, range - l);

      first += l;

    } else {
      // This probably increases too fast.
      weight -= std::distance(itr, range) * std::distance(itr, range);
    }

    itr = range;
  }

  // These values are all arbritrary...
  if (!dontSkip && weight > 0)
    return last;

  return first;
}

ChunkList::chunk_address_result
ChunkList::find_address(void* ptr) {
  auto first = begin();
  auto last  = end();

  for (; first != last; first++) {
    if (!first->is_valid())
      continue;

    auto partition = first->chunk()->find_address(ptr);

    if (partition != first->chunk()->end())
      return chunk_address_result(first, partition);
  }

  return chunk_address_result(end(), Chunk::iterator());
}

} // namespace torrent

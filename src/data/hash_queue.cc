#include "config.h"

#include "data/hash_queue.h"

#include <cassert>
#include <functional>
#include <utility>

#include "data/hash_check_queue.h"
#include "data/hash_chunk.h"
#include "data/thread_disk.h"
#include "download/download_context.h"
#include "torrent/data/download_data.h"
#include "torrent/exceptions.h"
#include "torrent/system/callbacks.h"
#include "torrent/utils/log.h"
#include "torrent/utils/string_manip.h"

#define LT_LOG_DEBUG(data, log_fmt, ...)                                 \
  lt_log_print_hash(LOG_STORAGE_DEBUG, data->hash(), "hash_queue : " log_fmt, __VA_ARGS__);

namespace torrent {

void
HashQueue::register_events(download::DownloadContext* context, HashQueueNode::id_type id) {
  context->do_close.emplace_back([this, id] { remove(id); });
}

struct HashQueueEqual {
  HashQueueEqual(HashQueueNode::id_type id, uint32_t index) : m_id(id), m_index(index) {}

  bool operator () (const HashQueueNode& q) const { return m_id == q.id() && m_index == q.get_index(); }

  HashQueueNode::id_type m_id;
  uint32_t              m_index;
};

struct HashQueueWillneed {
  HashQueueWillneed(int bytes) : m_bytes(bytes) {}

  bool operator () (HashQueueNode& q) { return (m_bytes -= q.call_willneed()) <= 0; }

  int m_bytes;
};

// If madvise is not available it will always mark the pages as being
// in memory, thus we don't need to modify m_maxTries to have full
// disk usage. But this may cause too much blocking as it will think
// everything is in memory, thus we need to throttle.

// If we're done immediately, move the chunk to the front of the list so
// the next work cycle gets stuff done.
void
HashQueue::push_back(ChunkHandle handle, HashQueueNode::id_type id, slot_done_type d, ChunkHasher hasher) {
  LT_LOG_DEBUG(id, "add to queue : index:%" PRIu32 ".", handle.index());

  if (!handle.is_loaded())
    throw internal_error("HashQueue::add(...) received an invalid chunk");

  auto* hash_chunk = new HashChunk(handle, std::move(hasher));

  base_type::push_back(HashQueueNode(id, hash_chunk, std::move(d)));

  ThreadDisk::thread_disk()->hash_check_queue()->push_back(hash_chunk);
}

bool
HashQueue::has(HashQueueNode::id_type id) {
  return std::any_of(begin(), end(), [id](const auto& n) { return id == n.id(); });
}

bool
HashQueue::has(HashQueueNode::id_type id, uint32_t index) {
  return std::any_of(begin(), end(), HashQueueEqual(id, index));
}

void
HashQueue::remove(HashQueueNode::id_type id) {
  base_type::erase(std::remove_if(begin(), end(), [id, this](auto& itr) {
    if (itr.id() != id)
      return false;

    HashChunk *hash_chunk = itr.get_chunk();

    LT_LOG_DEBUG(id, "remove from queue : index:%" PRIu32 ".", hash_chunk->handle().index());

    bool result = ThreadDisk::thread_disk()->hash_check_queue()->remove(hash_chunk);

    // The hash chunk was not found, so we need to wait until the hash
    // check finishes.
    if (!result) {
      while (true) {
        {
          auto lock = std::scoped_lock(m_done_chunks_lock);

          auto itr = m_done_chunks.find(hash_chunk);

          if (itr != m_done_chunks.end()) {
            m_done_chunks.erase(itr);
            break;
          }
        }

        m_has_done_chunks.wait(false);
      }
    }

    itr.slot_done()(*hash_chunk->chunk(), {});
    itr.clear();

    return true;
  }), end());
}

void
HashQueue::clear() {
  if (!empty())
    throw internal_error("HashQueue::clear() called but valid nodes were found.");

  // Replace with a dtor check to ensure it is empty?
  //   std::for_each(begin(), end(), std::mem_fn(&HashQueueNode::clear));
  //   base_type::clear();
}

void
HashQueue::work() {
  assert(std::this_thread::get_id() == main_thread::thread_id());

  auto pop_next_fn = [this]() -> done_chunks_type::value_type {
      auto guard = std::scoped_lock(m_done_chunks_lock);

      if (m_done_chunks.empty()) {
        // Only clear the flag at the to ensure no unnessary callbacks are added.
        m_has_done_chunks = false;
        return {nullptr, {}};
      }

      auto value = std::move(*m_done_chunks.begin());
      m_done_chunks.erase(m_done_chunks.begin());

      return value;
    };

  while (true) {
    auto [hash_chunk, hash_value] = pop_next_fn();

    if (hash_chunk == nullptr)
      break;

    // TODO: This is not optimal as we jump around... Check for front
    // of HashQueue in done_chunks instead.

    auto itr = std::find_if(begin(), end(), [hash_chunk](auto& node) { return node.get_chunk() == hash_chunk; });

    // TODO: Fix this...
    if (itr == end())
      throw internal_error("Could not find done chunk's node.");

    LT_LOG_DEBUG(itr->id(), "pass to owner : index:%" PRIu32 " hash:%s.",
                hash_chunk->handle().index(), utils::transform_to_hex_str(hash_value).c_str());

    HashQueueNode::slot_done_type slotDone = itr->slot_done();
    base_type::erase(itr);

    slotDone(hash_chunk->handle(), hash_view::from_view_no_check(hash_value));
    delete hash_chunk;
  }
}

void
HashQueue::chunk_done(HashChunk* hash_chunk, const std::string& hash_value) {
  assert(std::this_thread::get_id() == disk_thread::thread_id());

  auto lock = std::scoped_lock(m_done_chunks_lock);

  // TODO: Should we use try_emplace and check for duplicates here?
  m_done_chunks[hash_chunk] = hash_value;

  bool expected = false;

  if (m_has_done_chunks.compare_exchange_strong(expected, true)) {
    main_thread::callback([this] { work(); });

    m_has_done_chunks.notify_all();
  }
}

} // namespace torrent

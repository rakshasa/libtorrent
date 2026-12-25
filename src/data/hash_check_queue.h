#ifndef LIBTORRENT_DATA_HASH_CHECK_QUEUE_H
#define LIBTORRENT_DATA_HASH_CHECK_QUEUE_H

#include <deque>
#include <functional>
#include <mutex>

#include "torrent/common.h"

// TODO: Create separate directory for thread_disk's hash checking code.

namespace torrent {

class ChunkListNode;
class HashString;
class HashChunk;

class align_cacheline HashCheckQueue : private std::deque<HashChunk*> {
public:
  using base_type         = std::deque<HashChunk*>;
  using slot_chunk_handle = std::function<void(HashChunk*, const HashString&)>;
  using slot_chunk_node   = std::function<void(const ChunkListNode*)>;

  using base_type::iterator;

  using base_type::empty;
  using base_type::size;

  using base_type::begin;
  using base_type::end;
  using base_type::front;
  using base_type::back;

  HashCheckQueue();
  ~HashCheckQueue();

  // Guarded functions for adding new...

  void                push_back(HashChunk* node);
  void                perform();

  bool                remove(HashChunk* node);

  slot_chunk_handle&  slot_chunk_done()         { return m_slot_chunk_done; }

  // Optional, waits for the blocks of the chunk that are not yet in the file.
  slot_chunk_node&    slot_wait_until_written() { return m_slot_wait_until_written; }

private:
  std::mutex          m_lock;
  slot_chunk_handle   m_slot_chunk_done;
  slot_chunk_node     m_slot_wait_until_written;
};

} // namespace torrent

#endif

#ifndef LIBTORRENT_DATA_HASH_QUEUE_H
#define LIBTORRENT_DATA_HASH_QUEUE_H

#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <string>

#include "hash_queue_node.h"
#include "chunk_handle.h"

namespace torrent {

class HashChunk;
class ThreadDisk;
namespace download { struct DownloadContext; }

// Calculating hash of incore memory is blindingly fast, it's always
// the loading from swap/disk that takes time. So with the exception
// of large resumed downloads, try to check the hash immediately. This
// helps us in getting as much done as possible while the pages are in
// memory.

class HashQueue : private std::deque<HashQueueNode> {
public:
  using base_type        = std::deque<HashQueueNode>;
  using done_chunks_type = std::map<HashChunk*, std::string>;

  using slot_done_type = HashQueueNode::slot_done_type;
  using slot_bool      = std::function<void(bool)>;

  using base_type::iterator;

  using base_type::empty;
  using base_type::size;

  using base_type::begin;
  using base_type::end;
  using base_type::front;
  using base_type::back;

  HashQueue() = default;
  ~HashQueue() { clear(); }

  void                register_events(download::DownloadContext* context, HashQueueNode::id_type id);

  void                push_back(ChunkHandle handle, HashQueueNode::id_type id, slot_done_type d, ChunkHasher hasher = Sha1());

  bool                has(HashQueueNode::id_type id);
  bool                has(HashQueueNode::id_type id, uint32_t index);

  void                remove(HashQueueNode::id_type id);
  void                clear();

  void                work();

  void                chunk_done(HashChunk* hash_chunk, const std::string& hash_value);

private:
  align_cacheline std::mutex m_done_chunks_lock;
  done_chunks_type           m_done_chunks;

  align_cacheline std::atomic<bool> m_has_done_chunks{};
};

} // namespace torrent

#endif

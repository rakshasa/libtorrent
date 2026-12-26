#ifndef LIBTORRENT_DATA_CHUNK_LIST_H
#define LIBTORRENT_DATA_CHUNK_LIST_H

#include <functional>
#include <string>
#include <vector>

#include "chunk.h"
#include "chunk_handle.h"
#include "chunk_list_node.h"

namespace torrent {

class ChunkManager;
class Content;
class DownloadData;
class FileList;

namespace download {
class DownloadCore;
struct DownloadContext;
}

class ChunkList : private std::vector<ChunkListNode> {
public:
  using size_type  = uint32_t;
  using base_type  = std::vector<ChunkListNode>;
  using Queue      = std::vector<ChunkListNode*>;
  using cache_list = std::vector<std::pair<std::string, uint64_t>>;

  using slot_chunk_index = std::function<Chunk*(uint32_t, int)>;
  using slot_value       = std::function<uint64_t()>;
  using slot_string      = std::function<void(const std::string&)>;
  using slot_free_space  = std::function<uint64_t(cache_list&)>;

  using base_type::value_type;
  using base_type::reference;
  using base_type::difference_type;

  using base_type::iterator;
  using base_type::reverse_iterator;
  using base_type::const_iterator;

  using base_type::begin;
  using base_type::end;
  using base_type::size;
  using base_type::empty;
  using base_type::operator[];

  enum sync_flags {
    sync_all          = (1 << 0),
    sync_force        = (1 << 1),
    sync_safe         = (1 << 2),
    sync_sloppy       = (1 << 3),
    sync_use_timeout  = (1 << 4),
    sync_ignore_error = (1 << 5)
  };

  enum get_flags {
    get_writable      = (1 << 0),
    get_blocking      = (1 << 1),
    get_nonblock      = (1 << 2),
    get_hashing       = (1 << 3),
    get_not_hashing   = (1 << 4),
    get_dont_log      = (1 << 5)
  };

  enum release_flags {
    release_default   = 0,
    release_dont_log  = (1 << 0)
  };

  static constexpr int flag_active = (1 << 0);

  ChunkList() = default;
  ~ChunkList() { clear(); }

  void                register_events(download::DownloadContext* context);

  int                 flags() const                       { return m_flags; }

  void                set_flags(int flags)                { m_flags |= flags; }
  void                unset_flags(int flags)              { m_flags &= ~flags; }
  void                change_flags(int flags, bool state) { if (state) set_flags(flags); else unset_flags(flags); }

  uint32_t            chunk_size() const                  { return m_chunk_size; }
  size_type           queue_size() const                  { return m_queue.size(); }

  DownloadData*       data()                              { return m_data; }

  void                set_data(DownloadData* data)        { m_data = data; }
  void                set_manager(ChunkManager* manager)  { m_manager = manager; }
  void                set_chunk_size(uint32_t cs)         { m_chunk_size = cs; }

  void                resize(size_type to_size);
  void                clear();

  ChunkHandle         get(size_type index, get_flags flags);
  void                release(ChunkHandle* handle, release_flags flags);

  // Replace use_timeout with something like performance related
  // keyword. Then use that flag to decide if we should skip
  // non-continious regions.

  // Returns the number of failed syncs.
  uint32_t            sync_chunks(cache_list& cache, sync_flags flags);
  uint32_t            sync_chunks_no_cache(sync_flags flags);

  slot_string&        slot_storage_error()        { return m_slot_storage_error; }
  slot_chunk_index&   slot_create_chunk()         { return m_slot_create_chunk; }
  slot_chunk_index&   slot_create_hashing_chunk() { return m_slot_create_hashing_chunk; }
  slot_free_space&    slot_free_diskspace()       { return m_slot_free_diskspace; }

  using chunk_address_result = std::pair<iterator, Chunk::iterator>;

  chunk_address_result find_address(void* ptr);

private:
  ChunkList(const ChunkList&) = delete;
  ChunkList& operator=(const ChunkList&) = delete;

  inline bool         is_queued(ChunkListNode* node);

  inline void         clear_chunk(ChunkListNode* node, release_flags flags);
  inline bool         sync_chunk(ChunkListNode* node, std::pair<int,bool> options);

  Queue::iterator     partition_optimize(Queue::iterator first, Queue::iterator last, int weight, int maxDistance, bool dontSkip);

  static Queue::iterator seek_range(Queue::iterator first, Queue::iterator last);
  inline bool            check_node(ChunkListNode* node);

  static std::pair<int,bool> sync_options(ChunkListNode* node, sync_flags flags);

  DownloadData*      m_data{};
  ChunkManager*       m_manager{};
  Queue               m_queue;

  int                 m_flags{0};
  uint32_t            m_chunk_size{0};

  slot_string         m_slot_storage_error;
  slot_chunk_index    m_slot_create_chunk;
  slot_chunk_index    m_slot_create_hashing_chunk;
  slot_free_space     m_slot_free_diskspace;
};

inline ChunkList::sync_flags
operator|(ChunkList::sync_flags a, ChunkList::sync_flags b) {
  return static_cast<ChunkList::sync_flags>(static_cast<int>(a) | static_cast<int>(b));
}

inline ChunkList::get_flags
operator|(ChunkList::get_flags a, ChunkList::get_flags b) {
  return static_cast<ChunkList::get_flags>(static_cast<int>(a) | static_cast<int>(b));
}

inline ChunkList::release_flags
operator|(ChunkList::release_flags a, ChunkList::release_flags b) {
  return static_cast<ChunkList::release_flags>(static_cast<int>(a) | static_cast<int>(b));
}

} // namespace torrent

#endif

#ifndef LIBTORRENT_DATA_HASH_CHECKER_H
#define LIBTORRENT_DATA_HASH_CHECKER_H

#include <cinttypes>
#include <functional>
#include <string>

#include "data/chunk_handle.h"
#include "torrent/ext/ranges.h"
#include "torrent/system/callbacks.h"
#include "torrent/system/scheduler.h"

namespace torrent {

class ChunkList;
class HashQueue;
namespace download {
class PieceLayers;
struct DownloadContext;
}

namespace data {

class HashChecker {
public:
  using Ranges = ext::ranges<uint32_t>;

  using slot_chunk_handle = std::function<void(ChunkHandle)>;
  using hash_done_type    = std::function<void(const ChunkHandle&, bool)>;
  using index_type        = std::function<void(uint32_t)>;

  HashChecker(ChunkList* c, HashQueue* hash_queue, const std::string& hashes, const download::PieceLayers* piece_layers, download::DownloadContext* context);
  ~HashChecker() { clear(); }

  // The metadata of a BEP 52 magnet link has a SHA-256 hash.
  void                set_sha256()                           { m_sha256 = true; }

  bool                start(bool try_quick);
  void                clear();

  bool                is_checking() const                    { return m_outstanding >= 0; }
  bool                is_checked() const;

  void                confirm_checked();

  Ranges&             hashing_ranges()                       { return m_ranges; }
  uint32_t            position() const                       { return m_position; }
  uint32_t            outstanding() const                    { return m_outstanding; }

  int                 error_number() const                   { return m_errno; }
  const std::string&  error_message() const                  { return m_error_message; }

  auto&               slot_hash_done()                       { return m_slot_hash_done; }
  auto&               slot_chunk_completed()                 { return m_slot_chunk_completed; }
  auto&               slot_checked()                         { return m_slot_checked; }

  auto&               delay_retry()                          { return m_delay_retry; }

  void                check_chunk(ChunkHandle handle, bool hashing);
  void                receive_hash_done(ChunkHandle handle, const char* hash);

  void                receive_chunkdone(uint32_t index);
  void                receive_chunk_cleared(uint32_t index);

private:
  void                queue(bool quick);
  void                queue_checked();

  bool                is_matching(uint32_t index, const char* hash) const;

  unsigned int        m_position{0};
  int                 m_outstanding{-1};
  Ranges              m_ranges;

  int                 m_errno{0};
  std::string         m_error_message;

  ChunkList*          m_chunk_list;
  HashQueue*          m_hash_queue;

  // The SHA-1 hashes of the chunks, or the merkle trees of a BEP 52 torrent.
  const std::string&           m_hashes;
  const download::PieceLayers* m_piece_layers;
  bool                         m_sha256{};

  hash_done_type         m_slot_hash_done;
  index_type             m_slot_chunk_completed;
  std::function<void()>  m_slot_checked;
  system::callback_id    m_callback_checked{system::make_callback_id()};
  system::SchedulerEntry m_delay_retry;
};

} // namespace data
} // namespace torrent

#endif

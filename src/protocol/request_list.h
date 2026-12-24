#ifndef LIBTORRENT_REQUEST_LIST_H
#define LIBTORRENT_REQUEST_LIST_H

#include <optional>
#include <vector>

#include "torrent/data/block_transfer.h"
#include "torrent/ext/deque_buckets.h"
#include "torrent/system/scheduler.h"

namespace torrent {

class PeerChunks;
class Delegator;

class RequestList {
public:
  using queues_type = ext::deque_buckets<BlockTransfer*, 4>;

  static constexpr int bucket_queued    = 0;
  static constexpr int bucket_unordered = 1;
  static constexpr int bucket_stalled   = 2;
  static constexpr int bucket_choked    = 3;

  static constexpr std::chrono::microseconds timeout_remove_choked{6s};
  static constexpr std::chrono::microseconds timeout_choked_received{60s};
  static constexpr std::chrono::microseconds timeout_process_unordered{60s};

  RequestList();
  ~RequestList();

  // Some parameters here, like how fast we are downloading and stuff
  // when we start considering those.
  std::vector<const Piece*>  delegate(uint32_t maxPieces);
  std::vector<const Piece*>  delegate_allowed_fast(uint32_t max_pieces);

  void                 stall_initial();
  void                 stall_prolonged();

  void                 choked();
  void                 unchoked();

  // The peer won't send this piece, so it can be requested from another peer at once. Returns false
  // if it wasn't requested from this one.
  bool                 rejected(const Piece& piece);

  void                 clear();

  // The returned transfer must still be valid.
  bool                 downloading(const Piece& piece);

  void                 finished();
  void                 skipped();

  void                 transfer_dissimilar();

  bool                 is_downloading()                   { return m_transfer != NULL; }
  bool                 is_interested_in_active() const;

  const Piece&         next_queued_piece() const          { return m_queues.front(bucket_queued)->piece(); }

  bool                 queued_empty() const              { return m_queues.empty(bucket_queued); }
  size_t               queued_size() const               { return m_queues.size(bucket_queued); }
  bool                 unordered_empty() const           { return m_queues.empty(bucket_unordered); }
  size_t               unordered_size() const            { return m_queues.size(bucket_unordered); }
  bool                 stalled_empty() const             { return m_queues.empty(bucket_stalled); }
  size_t               stalled_size() const              { return m_queues.size(bucket_stalled); }
  bool                 choked_empty() const              { return m_queues.empty(bucket_choked); }
  size_t               choked_size() const               { return m_queues.size(bucket_choked); }

  uint32_t             pipe_size() const;
  uint32_t             calculate_pipe_size(uint32_t rate, uint32_t max_size);

  Delegator*           delegator()                       { return m_delegator; }
  void                 set_delegator(Delegator* d)       { m_delegator = d; }

  PeerChunks*          peer_chunks()                     { return m_peer_chunks; }
  void                 set_peer_chunks(PeerChunks* b)    { m_peer_chunks = b; }

  BlockTransfer*       transfer()                        { return m_transfer; }
  const BlockTransfer* transfer() const                  { return m_transfer; }

  const BlockTransfer* queued_front() const              { return m_queues.front(bucket_queued); }

private:
  std::vector<const Piece*>  queue_transfers(const std::vector<BlockTransfer*>& transfers);

  void                 delay_remove_choked();

  void                 prepare_process_unordered(queues_type::iterator itr);
  void                 delay_process_unordered();

  Delegator*           m_delegator{};
  PeerChunks*          m_peer_chunks{};

  BlockTransfer*       m_transfer{};

  queues_type          m_queues;

  std::optional<uint32_t> m_affinity;

  size_t                    m_last_unordered_position{0};

  torrent::system::SchedulerEntry m_delay_remove_choked;
  torrent::system::SchedulerEntry m_delay_process_unordered;
};

inline
RequestList::RequestList() {
  m_delay_remove_choked.slot()     = [this] { delay_remove_choked(); };
  m_delay_process_unordered.slot() = [this] { delay_process_unordered(); };
}

// TODO: Make sure queued_size is never too small.
inline uint32_t
RequestList::pipe_size() const {
  return queued_size() + stalled_size() + unordered_size() / 4;
}

} // namespace torrent

#endif

#ifndef LIBTORRENT_PROTOCOL_PEER_CHUNKS_H
#define LIBTORRENT_PROTOCOL_PEER_CHUNKS_H

#include <algorithm>
#include <deque>
#include <list>
#include <vector>

#include "net/throttle_node.h"
#include "torrent/bitfield.h"
#include "torrent/data/piece.h"
#include "torrent/ext/linked_unordered_set.h"
#include "torrent/rate.h"
#include "torrent/system/scheduler.h"
#include "utils/partial_queue.h"

namespace torrent {

class PeerInfo;

class PeerChunks {
public:
  using piece_list_type = torrent::ext::linked_unordered_set<Piece>;

  // Clients allow five to ten chunks.
  static constexpr size_t max_allowed_fast = 16;

  bool                is_seeder() const             { return m_bitfield.is_all_set(); }

  PeerInfo*           peer_info()                   { return m_peerInfo; }
  const PeerInfo*     peer_info() const             { return m_peerInfo; }
  void                set_peer_info(PeerInfo* p)    { m_peerInfo = p; }

  bool                using_counter() const         { return m_usingCounter; }
  void                set_using_counter(bool state) { m_usingCounter = state; }

  Bitfield*           bitfield()                    { return &m_bitfield; }
  const Bitfield*     bitfield() const              { return &m_bitfield; }

  auto*               download_cache()              { return &m_downloadCache; }

  auto*               upload_queue()                { return &m_uploadQueue; }
  const auto*         upload_queue() const          { return &m_uploadQueue; }
  auto*               cancel_queue()                { return &m_cancelQueue; }

  // The peer's requests that will not be answered with a piece, one reject each.
  auto*               reject_queue()                { return &m_reject_queue; }

  // The chunks the peer sends while it chokes us, in order and without duplicates.
  const auto*         allowed_fast() const          { return &m_allowed_fast; }
  bool                is_allowed_fast(uint32_t index) const;
  void                insert_allowed_fast(uint32_t index);
  void                erase_allowed_fast(uint32_t index);

  // Timer used to figure out what HAVE_PIECE messages have not been
  // sent.
  std::chrono::microseconds have_timer() const                          { return m_have_timer; }
  void                      set_have_timer(std::chrono::microseconds t) { m_have_timer = t; }

  Rate*               peer_rate()                   { return &m_peerRate; }
  const Rate*         peer_rate() const             { return &m_peerRate; }

  ThrottleNode*       download_throttle()           { return &m_downloadThrottle; }
  const ThrottleNode* download_throttle() const     { return &m_downloadThrottle; }
  ThrottleNode*       upload_throttle()             { return &m_uploadThrottle; }
  const ThrottleNode* upload_throttle() const       { return &m_uploadThrottle; }

private:
  PeerInfo*           m_peerInfo{};

  bool                m_usingCounter{false};

  Bitfield            m_bitfield;

  utils::PartialQueue m_downloadCache;

  piece_list_type     m_uploadQueue;
  piece_list_type     m_cancelQueue;
  std::deque<Piece>   m_reject_queue;

  std::vector<uint32_t> m_allowed_fast;

  std::chrono::microseconds m_have_timer{};

  Rate                m_peerRate{600};

  ThrottleNode        m_downloadThrottle{30};
  ThrottleNode        m_uploadThrottle{30};
};

inline bool
PeerChunks::is_allowed_fast(uint32_t index) const {
  return std::binary_search(m_allowed_fast.begin(), m_allowed_fast.end(), index);
}

inline void
PeerChunks::insert_allowed_fast(uint32_t index) {
  if (index >= m_bitfield.size_bits() || m_allowed_fast.size() >= max_allowed_fast)
    return;

  auto itr = std::lower_bound(m_allowed_fast.begin(), m_allowed_fast.end(), index);

  if (itr == m_allowed_fast.end() || *itr != index)
    m_allowed_fast.insert(itr, index);
}

inline void
PeerChunks::erase_allowed_fast(uint32_t index) {
  auto itr = std::lower_bound(m_allowed_fast.begin(), m_allowed_fast.end(), index);

  if (itr != m_allowed_fast.end() && *itr == index)
    m_allowed_fast.erase(itr);
}

} // namespace torrent

#endif

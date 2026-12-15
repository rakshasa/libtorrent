#ifndef LIBTORRENT_PROTOCOL_PEER_CHUNKS_H
#define LIBTORRENT_PROTOCOL_PEER_CHUNKS_H

#include <algorithm>
#include <list>

#include "net/throttle_node.h"
#include "torrent/bitfield.h"
#include "torrent/data/piece.h"
#include "torrent/exceptions.h"
#include "torrent/rate.h"
#include "torrent/system/scheduler.h"
#include "torrent/utils/linked_unordered_set.h"
#include "torrent/utils/unordered_vector.h"
#include "utils/partial_queue.h"

namespace torrent {

class PeerInfo;

class PeerChunks {
public:
  using piece_list_type = torrent::utils::linked_unordered_set<Piece>;

  bool                is_seeder() const             { return m_bitfield.is_all_set(); }

  PeerInfo*           peer_info()                   { return m_peerInfo; }
  const PeerInfo*     peer_info() const             { return m_peerInfo; }
  void                set_peer_info(PeerInfo* p)    { m_peerInfo = p; }

  bool                using_counter() const         { return m_usingCounter; }
  void                set_using_counter(bool state) { m_usingCounter = state; }

  Bitfield*           bitfield()                    { return &m_bitfield; }
  const Bitfield*     bitfield() const              { return &m_bitfield; }

  auto*               download_cache()              { return &m_downloadCache; }

  const auto*         upload_queue() const          { return &m_uploadQueue; }
  auto*               cancel_queue()                { return &m_cancelQueue; }

  bool                upload_queue_insert(const Piece& piece);
  bool                upload_queue_erase(const Piece& piece);
  Piece               upload_queue_pop_front();
  void                upload_queue_clear();

  uint32_t            upload_queue_end(uint32_t index) const;
  uint32_t            upload_queue_length(uint32_t index) const;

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

  struct upload_cache_entry {
    uint32_t index;
    uint32_t count;
    uint32_t length;
    uint32_t end;
  };

  void                upload_cache_remove(const Piece& piece);

  piece_list_type     m_uploadQueue;
  piece_list_type     m_cancelQueue;

  utils::unordered_vector<upload_cache_entry> m_upload_cache;

  std::chrono::microseconds m_have_timer{};

  Rate                m_peerRate{600};

  ThrottleNode        m_downloadThrottle{30};
  ThrottleNode        m_uploadThrottle{30};
};

inline bool
PeerChunks::upload_queue_insert(const Piece& piece) {
  if (!m_uploadQueue.insert_back(piece))
    return false;

  auto itr = std::find_if(m_upload_cache.begin(), m_upload_cache.end(), [&piece](auto& c) { return c.index == piece.index(); });

  if (itr == m_upload_cache.end()) {
    m_upload_cache.push_back({piece.index(), 1, piece.length(), piece.offset() + piece.length()});
    return true;
  }

  itr->count++;
  itr->length += piece.length();
  itr->end = std::max(itr->end, piece.offset() + piece.length());
  return true;
}

inline bool
PeerChunks::upload_queue_erase(const Piece& piece) {
  if (!m_uploadQueue.erase(piece))
    return false;

  upload_cache_remove(piece);
  return true;
}

inline Piece
PeerChunks::upload_queue_pop_front() {
  auto piece = m_uploadQueue.pop_front();

  upload_cache_remove(piece);
  return piece;
}

inline void
PeerChunks::upload_queue_clear() {
  m_uploadQueue.clear();
  m_upload_cache.clear();
}

inline uint32_t
PeerChunks::upload_queue_end(uint32_t index) const {
  auto itr = std::find_if(m_upload_cache.begin(), m_upload_cache.end(), [index](auto& c) { return c.index == index; });

  return itr != m_upload_cache.end() ? itr->end : 0;
}

inline uint32_t
PeerChunks::upload_queue_length(uint32_t index) const {
  auto itr = std::find_if(m_upload_cache.begin(), m_upload_cache.end(), [index](auto& c) { return c.index == index; });

  return itr != m_upload_cache.end() ? itr->length : 0;
}

inline void
PeerChunks::upload_cache_remove(const Piece& piece) {
  auto itr = std::find_if(m_upload_cache.begin(), m_upload_cache.end(), [&piece](auto& c) { return c.index == piece.index(); });

  if (itr == m_upload_cache.end())
    throw internal_error("PeerChunks::upload_cache_remove() piece not in cache.");

  itr->length -= piece.length();

  if (--itr->count == 0)
    m_upload_cache.erase(itr);
  else if (itr->end == piece.offset() + piece.length())
    itr->end = 0;
}

} // namespace torrent

#endif

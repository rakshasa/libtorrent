#ifndef LIBTORRENT_DELEGATOR_H
#define LIBTORRENT_DELEGATOR_H

#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "download/chunk_selector.h"
#include "torrent/data/transfer_list.h"
#include "utils/partial_queue.h"

namespace torrent {

class Block;
class BlockList;
class BlockTransfer;
class Piece;
class PeerChunks;
class PeerInfo;

class Delegator {
public:
  using slot_peer_chunk = std::function<ChunkSelector::find_result(PeerChunks*)>;
  using slot_wanted     = std::function<ChunkSelector::find_result(uint32_t)>;
  using slot_size       = std::function<uint32_t(uint32_t)>;
  using slot_bool       = std::function<bool()>;

  static constexpr unsigned int block_size = 1 << 14;

  TransferList*       transfer_list()                     { return &m_transfers; }
  const TransferList* transfer_list() const               { return &m_transfers; }

  std::vector<BlockTransfer*> delegate(PeerChunks* peerChunks, std::optional<uint32_t> affinity, uint32_t maxPieces);

  // Only from the chunks the peer sends while it chokes us.
  std::vector<BlockTransfer*> delegate_allowed_fast(PeerChunks* peer_chunks, uint32_t max_pieces);

  bool               get_aggressive() const               { return m_aggressive; }
  void               set_aggressive(bool a)               { m_aggressive = a; }

  slot_peer_chunk&   slot_chunk_find()                    { return m_slot_chunk_find; }
  slot_wanted&       slot_chunk_find_wanted()             { return m_slot_chunk_find_wanted; }
  slot_size&         slot_chunk_size()                    { return m_slot_chunk_size; }
  slot_bool&         slot_memory_short()                  { return m_slot_memory_short; }

private:
  static void        delegate_from_blocklist(std::vector<BlockTransfer*> &transfers, uint32_t maxPieces, BlockList* c, PeerInfo* peerInfo);
  BlockList*         insert_new_chunk(ChunkSelector::find_result pick, PeerChunks* peer_chunks);
  void               delegate_new_chunks(std::vector<BlockTransfer*> &transfers, uint32_t maxPieces, PeerChunks* pc);

  TransferList       m_transfers;

  bool               m_aggressive{false};

  // Propably should add a m_slotChunkStart thing, which will take
  // care of enabling etc, and will be possible to listen to.
  slot_peer_chunk    m_slot_chunk_find;
  slot_wanted        m_slot_chunk_find_wanted;
  slot_size          m_slot_chunk_size;
  slot_bool          m_slot_memory_short;
};

} // namespace torrent

#endif

#include "config.h"

#include "delegator.h"

#include <algorithm>

#include "torrent/bitfield.h"
#include "torrent/data/block.h"
#include "torrent/data/block_list.h"
#include "torrent/data/block_transfer.h"
#include "protocol/peer_chunks.h"

namespace torrent {

std::vector<BlockTransfer*>
Delegator::delegate(PeerChunks* peerChunks, std::optional<uint32_t> affinity, uint32_t maxPieces) {
  // TODO: Make sure we don't queue the same piece several time on the same peer when
  // it timeout cancels them.
  std::vector<BlockTransfer*> new_transfers;
  PeerInfo* peerInfo = peerChunks->peer_info();

  // Every piece being downloaded is mapped in whole. With large pieces and many peers, a new piece
  // for each peer needs more than the memory limit, and a peer whose piece cannot be mapped is
  // dropped. So when memory is short, finish the pieces already started before starting more.
  bool started_first = m_slot_memory_short();

  // Find piece with same index as affinity. This affinity should ensure that we
  // never start another piece while the chunk this peer used to download is still
  // in progress.

  // TODO: What if the hash failed? Don't want data from that peer again.
  if (affinity) {
    for (BlockList* itr : m_transfers) {
      if (new_transfers.size() >= maxPieces)
        return new_transfers;

      if (*affinity == itr->index())
        delegate_from_blocklist(new_transfers, maxPieces, itr, peerInfo);
    }
  }

  // Prioritize full seeders
  if (peerChunks->is_seeder()) {
    for (BlockList* itr : m_transfers) {
      if (new_transfers.size() >= maxPieces)
        return new_transfers;

      if (itr->by_seeder())
        delegate_from_blocklist(new_transfers, maxPieces, itr, peerInfo);
    }

    if (!started_first)
      delegate_new_chunks(new_transfers, maxPieces, peerChunks);
  }

  if (new_transfers.size() >= maxPieces)
    return new_transfers;

  // Find existing high priority pieces.
  for (BlockList* itr : m_transfers) {
    if (new_transfers.size() >= maxPieces)
      return new_transfers;

    if (itr->priority() == PRIORITY_HIGH && peerChunks->bitfield()->get(itr->index()))
      delegate_from_blocklist(new_transfers, maxPieces, itr, peerInfo);
  }

  // Create new pieces.
  if (!started_first)
    delegate_new_chunks(new_transfers, maxPieces, peerChunks);

  // Find existing normal priority pieces.
  for (BlockList* itr : m_transfers) {
    if (new_transfers.size() >= maxPieces)
      return new_transfers;

    if (itr->priority() == PRIORITY_NORMAL && peerChunks->bitfield()->get(itr->index()))
      delegate_from_blocklist(new_transfers, maxPieces, itr, peerInfo);
  }

  if (started_first)
    delegate_new_chunks(new_transfers, maxPieces, peerChunks);

  if (!m_aggressive)
    return new_transfers;

  // In aggressive mode, look for possible downloads that already have
  // one or more transfers queued.

  // No more than 4 per piece.
  uint16_t overlapped = 5;

  for (BlockList* itr : m_transfers) {
    if (new_transfers.size() >= maxPieces)
      return new_transfers;

    if (peerChunks->bitfield()->get(itr->index()) && itr->priority() != PRIORITY_OFF) {
      for (auto bl_itr = itr->begin(); bl_itr != itr->end() && overlapped != 0; bl_itr++) {
        if (new_transfers.size() >= maxPieces || bl_itr->size_not_stalled() >= overlapped)
          break;

        if (!bl_itr->is_finished()) {
          BlockTransfer* inserted_info = bl_itr->insert(peerInfo);
          if (inserted_info != NULL) {
            new_transfers.push_back(inserted_info);
            overlapped = bl_itr->size_not_stalled();
          }
        }
      }
    }
  }

  return new_transfers;
}

std::vector<BlockTransfer*>
Delegator::delegate_allowed_fast(PeerChunks* peer_chunks, uint32_t max_pieces) {
  std::vector<BlockTransfer*> new_transfers;

  for (uint32_t index : *peer_chunks->allowed_fast()) {
    if (new_transfers.size() >= max_pieces)
      break;

    // A peer can allow chunks it doesn't have yet.
    if (!peer_chunks->bitfield()->get(index))
      continue;

    auto itr = m_transfers.find(index);

    if (itr != m_transfers.end()) {
      delegate_from_blocklist(new_transfers, max_pieces, *itr, peer_chunks->peer_info());
      continue;
    }

    auto pick = m_slot_chunk_find_wanted(index);

    if (pick.index == ChunkSelector::invalid_chunk)
      continue;

    delegate_from_blocklist(new_transfers, max_pieces, insert_new_chunk(pick, peer_chunks), peer_chunks->peer_info());
  }

  return new_transfers;
}

void
Delegator::delegate_new_chunks(std::vector<BlockTransfer*> &transfers, uint32_t maxPieces, PeerChunks* pc) {
  // Find new chunks and if successful, add all possible pieces into `transfers`
  while (transfers.size() < maxPieces) {
    auto pick = m_slot_chunk_find(pc);

    if (pick.index == ChunkSelector::invalid_chunk)
      return;

    delegate_from_blocklist(transfers, maxPieces, insert_new_chunk(pick, pc), pc->peer_info());
  }
}

BlockList*
Delegator::insert_new_chunk(ChunkSelector::find_result pick, PeerChunks* peer_chunks) {
  auto itr = m_transfers.insert(Piece(pick.index, 0, m_slot_chunk_size(pick.index)), block_size);

  (*itr)->set_by_seeder(peer_chunks->is_seeder());

  if (pick.high)
    (*itr)->set_priority(PRIORITY_HIGH);
  else
    (*itr)->set_priority(PRIORITY_NORMAL);

  return *itr;
}

void
Delegator::delegate_from_blocklist(std::vector<BlockTransfer*> &transfers, uint32_t maxPieces, BlockList* c, PeerInfo* peerInfo) {
  auto first = std::find_if(c->begin() + c->first_wanted(), c->end(), [](const auto& block) { return block.is_wanted(); });

  c->set_first_wanted(first - c->begin());

  for (auto i = first; i != c->end() && transfers.size() < maxPieces; ++i) {
    // If not finished and stalled, and no one is downloading this, then assign
    if (i->is_wanted() && i->size_all() == 0)
      transfers.push_back(i->insert(peerInfo));
  }

  if (transfers.size() >= maxPieces)
    return;

  // Fill any remaining slots with potentially stalled pieces.
  for (auto i = first; i != c->end() && transfers.size() < maxPieces; ++i) {
    if (i->is_wanted()) {
      BlockTransfer* inserted_info = i->insert(peerInfo);
      if (inserted_info != NULL)
        transfers.push_back(inserted_info);
    }
  }
}

} // namespace torrent

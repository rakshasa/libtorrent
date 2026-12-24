#include "config.h"

#include "request_list.h"

#include <algorithm>
#include <cassert>

#include "download/delegator.h"
#include "protocol/peer_chunks.h"
#include "torrent/data/block.h"
#include "torrent/data/block_list.h"
#include "torrent/exceptions.h"
#include "utils/instrumentation.h"

namespace torrent {

namespace {

constexpr instrumentation_enum instrumentation_added[] = {
  INSTRUMENTATION_TRANSFER_REQUESTS_QUEUED_ADDED,
  INSTRUMENTATION_TRANSFER_REQUESTS_UNORDERED_ADDED,
  INSTRUMENTATION_TRANSFER_REQUESTS_STALLED_ADDED,
  INSTRUMENTATION_TRANSFER_REQUESTS_CHOKED_ADDED
};
constexpr instrumentation_enum instrumentation_moved[] = {
  INSTRUMENTATION_TRANSFER_REQUESTS_QUEUED_MOVED,
  INSTRUMENTATION_TRANSFER_REQUESTS_UNORDERED_MOVED,
  INSTRUMENTATION_TRANSFER_REQUESTS_STALLED_MOVED,
  INSTRUMENTATION_TRANSFER_REQUESTS_CHOKED_MOVED
};
constexpr instrumentation_enum instrumentation_removed[] = {
  INSTRUMENTATION_TRANSFER_REQUESTS_QUEUED_REMOVED,
  INSTRUMENTATION_TRANSFER_REQUESTS_UNORDERED_REMOVED,
  INSTRUMENTATION_TRANSFER_REQUESTS_STALLED_REMOVED,
  INSTRUMENTATION_TRANSFER_REQUESTS_CHOKED_REMOVED
};
constexpr instrumentation_enum instrumentation_total[] = {
  INSTRUMENTATION_TRANSFER_REQUESTS_QUEUED_TOTAL,
  INSTRUMENTATION_TRANSFER_REQUESTS_UNORDERED_TOTAL,
  INSTRUMENTATION_TRANSFER_REQUESTS_STALLED_TOTAL,
  INSTRUMENTATION_TRANSFER_REQUESTS_CHOKED_TOTAL
};

using queues_type = RequestList::queues_type;

void
push_request(queues_type& queues, unsigned int index, BlockTransfer* transfer) {
  queues.push_back(index, transfer);
  instrumentation_update(instrumentation_added[index], 1);
  instrumentation_update(instrumentation_total[index], 1);
}

BlockTransfer*
take_request(queues_type& queues, unsigned int index, queues_type::iterator itr) {
  auto* transfer = *itr;
  queues.erase(index, itr);
  instrumentation_update(instrumentation_removed[index], 1);
  instrumentation_update(instrumentation_total[index], -1);
  return transfer;
}

void
destroy_requests(queues_type& queues, unsigned int index, queues_type::iterator first, queues_type::iterator last) {
  auto count = std::distance(first, last);
  instrumentation_update(instrumentation_removed[index], count);
  instrumentation_update(instrumentation_total[index], -count);
  std::for_each(first, last, [](BlockTransfer* transfer) { Block::release(transfer); });
  queues.erase(index, first, last);
}

void
clear_requests(queues_type& queues, unsigned int index) {
  destroy_requests(queues, index, queues.begin(index), queues.end(index));
}

void
move_requests(queues_type& queues, unsigned int source, queues_type::iterator first, queues_type::iterator last, unsigned int destination) {
  auto count = std::distance(first, last);
  instrumentation_update(instrumentation_moved[source], count);
  instrumentation_update(instrumentation_total[source], -count);
  instrumentation_update(instrumentation_added[destination], count);
  instrumentation_update(instrumentation_total[destination], count);

  if (queues.empty(destination) && first == queues.begin(source) && last == queues.end(source)) {
    queues.swap(source, destination);
    return;
  }

  queues.insert(destination, queues.end(destination), first, last);
  queues.erase(source, first, last);
}

void
move_requests(queues_type& queues, unsigned int source, unsigned int destination) {
  move_requests(queues, source, queues.begin(source), queues.end(source), destination);
}

} // namespace

// TODO: Add a to-be-cancelled list, timer, and use that to avoid
// cancelling pieces on CHOKE->UNCHOKE weirdness in some clients.
//
// Right after this the client should always be allowed to queue more
// pieces, perhaps add a timer for last choke and check the request
// time on the queued pieces. This makes it possible to get going
// again if the remote queue got cleared.

// It is assumed invalid transfers have been removed.
struct request_list_same_piece {
  request_list_same_piece(const Piece& p) : m_piece(p) {}

  bool operator () (const BlockTransfer* d) const {
    return
      m_piece.index() == d->piece().index() &&
      m_piece.offset() == d->piece().offset();
  }

  Piece m_piece;
};

RequestList::~RequestList() {
  assert(m_transfer == nullptr);
  assert(m_queues.empty());

  torrent::this_thread::scheduler()->erase(&m_delay_remove_choked);
  torrent::this_thread::scheduler()->erase(&m_delay_process_unordered);
}

std::vector<const Piece*>
RequestList::delegate(uint32_t maxPieces) {
  return queue_transfers(m_delegator->delegate(m_peer_chunks, m_affinity, maxPieces));
}

std::vector<const Piece*>
RequestList::delegate_allowed_fast(uint32_t max_pieces) {
  return queue_transfers(m_delegator->delegate_allowed_fast(m_peer_chunks, max_pieces));
}

std::vector<const Piece*>
RequestList::queue_transfers(const std::vector<BlockTransfer*>& transfers) {
  std::vector<const Piece*> pieces;

  if (transfers.empty())
    return pieces;

  instrumentation_update(INSTRUMENTATION_TRANSFER_REQUESTS_DELEGATED, transfers.size());

  for (auto transfer : transfers) {
    push_request(m_queues, bucket_queued, transfer);
    pieces.push_back(&transfer->piece());
  }

  // Use the last index returned for the next affinity
  m_affinity = transfers.back()->index();

  return pieces;
}

void
RequestList::stall_initial() {
  std::for_each(m_queues.begin(bucket_queued), m_queues.end(bucket_queued), &Block::stalled);
  move_requests(m_queues, bucket_queued, bucket_stalled);
  std::for_each(m_queues.begin(bucket_unordered), m_queues.end(bucket_unordered), &Block::stalled);
  move_requests(m_queues, bucket_unordered, bucket_stalled);
}

void
RequestList::stall_prolonged() {
  if (m_transfer != nullptr)
    Block::stalled(m_transfer);

  std::for_each(m_queues.begin(bucket_queued), m_queues.end(bucket_queued), &Block::stalled);
  move_requests(m_queues, bucket_queued, bucket_stalled);
  std::for_each(m_queues.begin(bucket_unordered), m_queues.end(bucket_unordered), &Block::stalled);
  move_requests(m_queues, bucket_unordered, bucket_stalled);

  // Currently leave the the requests until the peer gets disconnected. (?)
}

void
RequestList::choked() {
  // The peer still answers the requests for the chunks it allowed, those stay queued.
  auto first_dropped = std::stable_partition(m_queues.begin(bucket_queued), m_queues.end(bucket_queued), [this](auto* transfer) {
      return m_peer_chunks->is_allowed_fast(transfer->index());
    });

  if (first_dropped == m_queues.end(bucket_queued) && m_queues.empty(bucket_unordered) && m_queues.empty(bucket_stalled))
    return;

  move_requests(m_queues, bucket_queued, first_dropped, m_queues.end(bucket_queued), bucket_choked);
  move_requests(m_queues, bucket_unordered, bucket_choked);
  move_requests(m_queues, bucket_stalled, bucket_choked);

  torrent::this_thread::scheduler()->update_wait_for_ceil_seconds(&m_delay_remove_choked, timeout_remove_choked);
}

void
RequestList::unchoked() {
  // Clear choked queue if the peer doesn't start sending previously
  // requested pieces.
  //
  // This handles the case where a peer does a choke immediately
  // followed unchoke before starting to send pieces.

  if (!m_queues.empty(bucket_choked))
    torrent::this_thread::scheduler()->update_wait_for_ceil_seconds(&m_delay_remove_choked, timeout_remove_choked);
  else
    torrent::this_thread::scheduler()->erase(&m_delay_remove_choked);
}

bool
RequestList::rejected(const Piece& piece) {
  auto [bucket, itr] = ext::find_if_in_buckets(m_queues, request_list_same_piece(piece));

  if (bucket == queues_type::bucket_count)
    return false;

  if (bucket == bucket_unordered &&
      std::distance(m_queues.begin(bucket), itr) < static_cast<std::ptrdiff_t>(m_last_unordered_position))
    m_last_unordered_position--;

  Block::release(take_request(m_queues, bucket, itr));

  if (m_queues.empty(bucket_choked))
    torrent::this_thread::scheduler()->erase(&m_delay_remove_choked);

  return true;
}

void
RequestList::delay_remove_choked() {
  clear_requests(m_queues, bucket_choked);
}

void
RequestList::prepare_process_unordered(queues_type::iterator itr) {
  move_requests(m_queues, bucket_queued, m_queues.begin(bucket_queued), itr, bucket_unordered);

  if (m_delay_process_unordered.is_scheduled())
    return;

  torrent::this_thread::scheduler()->wait_for_ceil_seconds(&m_delay_process_unordered, timeout_process_unordered);

  // TODO: Review if this should always be updated.
  m_last_unordered_position = unordered_size();
}

void
RequestList::delay_process_unordered() {
  m_last_unordered_position = std::min(m_last_unordered_position, unordered_size());

  instrumentation_update(INSTRUMENTATION_TRANSFER_REQUESTS_FINISHED, m_last_unordered_position);

  destroy_requests(m_queues, bucket_unordered,
                   m_queues.begin(bucket_unordered),
                   m_queues.begin(bucket_unordered) + m_last_unordered_position);

  m_last_unordered_position = unordered_size();

  if (m_last_unordered_position != 0)
    torrent::this_thread::scheduler()->wait_for_ceil_seconds(&m_delay_process_unordered, timeout_process_unordered);
}

void
RequestList::clear() {
  if (is_downloading())
    skipped();

  clear_requests(m_queues, bucket_queued);
  clear_requests(m_queues, bucket_unordered);
  clear_requests(m_queues, bucket_stalled);
  clear_requests(m_queues, bucket_choked);
}

bool
RequestList::downloading(const Piece& piece) {
  if (m_transfer != nullptr)
    throw internal_error("RequestList::downloading(...) m_transfer != nullptr.");

  instrumentation_update(INSTRUMENTATION_TRANSFER_REQUESTS_DOWNLOADING, 1);

  auto itr = ext::find_if_in_buckets(m_queues, request_list_same_piece(piece));

  switch (itr.first) {
  case bucket_queued:
    if (itr.second != m_queues.begin(bucket_queued))
      prepare_process_unordered(itr.second);

    m_transfer = take_request(m_queues, itr.first, itr.second);
    break;

  case bucket_unordered:
    // Do unordered take of element here to avoid copy shifting the whole deque. (?)
    //
    // Alternatively, move back some elements to bucket_queued.

    if (std::distance(m_queues.begin(itr.first), itr.second) < static_cast<std::ptrdiff_t>(m_last_unordered_position))
      m_last_unordered_position--;

    m_transfer = take_request(m_queues, itr.first, itr.second);
    break;

  case bucket_stalled:
    // Do special handling of unordered pieces.

    m_transfer = take_request(m_queues, itr.first, itr.second);
    break;
  case bucket_choked:
    m_transfer = take_request(m_queues, itr.first, itr.second);

    // We make sure that the choked queue eventually gets cleared if
    // the peer has skipped sending some pieces from the choked queue.
    torrent::this_thread::scheduler()->update_wait_for_ceil_seconds(&m_delay_remove_choked, timeout_choked_received);
    break;

  default:
    goto downloading_error;
  }

  // We received an invalid piece length, propably zero length due to
  // the peer not being able to transfer the requested piece.
  //
  // We need to replace the current BlockTransfer so Block can keep
  // the unmodified BlockTransfer.
  if (piece.length() != m_transfer->piece().length()) {
    if (piece.length() != 0)
      throw communication_error("Peer sent a piece with wrong, non-zero, length.");

    Block::release(m_transfer);
    goto downloading_error;
  }

  // Check if piece isn't wanted anymore. Do this after the length
  // check to ensure we return a correct BlockTransfer.
  if (!m_transfer->is_valid())
    return false;

  m_transfer->block()->transfering(m_transfer);
  return true;

 downloading_error:
  // Create a dummy BlockTransfer object to hold the piece
  // information.
  m_transfer = new BlockTransfer();
  Block::create_dummy(m_transfer, m_peer_chunks->peer_info(), piece);

  instrumentation_update(INSTRUMENTATION_TRANSFER_REQUESTS_UNKNOWN, 1);

  return false;
}

// Must clear the downloading piece.
void
RequestList::finished() {
  if (!is_downloading())
    throw internal_error("RequestList::finished() called but no transfer is in progress.");

  if (!m_transfer->is_valid())
    throw internal_error("RequestList::finished() called but transfer is invalid.");

  BlockTransfer* transfer = m_transfer;
  m_transfer = nullptr;

  m_delegator->transfer_list()->finished(transfer);

  instrumentation_update(INSTRUMENTATION_TRANSFER_REQUESTS_FINISHED, 1);
}

void
RequestList::skipped() {
  if (!is_downloading())
    throw internal_error("RequestList::skip() called but no transfer is in progress.");

  Block::release(m_transfer);
  m_transfer = nullptr;

  instrumentation_update(INSTRUMENTATION_TRANSFER_REQUESTS_SKIPPED, 1);
}

// Data downloaded by this non-leading transfer does not match what we
// already have.
void
RequestList::transfer_dissimilar() {
  if (!is_downloading())
    throw internal_error("RequestList::transfer_dissimilar() called but no transfer is in progress.");

  auto dummy = new BlockTransfer();

  Block::create_dummy(dummy, m_peer_chunks->peer_info(), m_transfer->piece());
  dummy->set_position(m_transfer->position());

  // TODO.... peer_info still on a block we no longer control?..
  m_transfer->block()->transfer_dissimilar(m_transfer);
  m_transfer = dummy;
}

bool
RequestList::is_interested_in_active() const {
  auto list = m_delegator->transfer_list();
  return std::any_of(list->begin(), list->end(), [this](auto transfer) { return m_peer_chunks->bitfield()->get(transfer->index()); });
}

uint32_t
RequestList::calculate_pipe_size(uint32_t rate, uint32_t max_size) {
  // Change into KB.
  rate /= 1024;

  uint32_t size;

  if (!m_delegator->get_aggressive()) {
    if (rate < 20)
      size = rate + 2;
    else
      size = rate / 5 + 18;

  } else {
    if (rate < 10)
      size = rate / 5 + 1;
    else
      size = rate / 10 + 2;
  }

  return std::min(size, max_size);
}

} // namespace torrent

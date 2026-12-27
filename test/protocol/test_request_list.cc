#include "config.h"

#include "test/protocol/test_request_list.h"

#include "download/delegator.h"
#include "protocol/extensions.h"
#include "protocol/peer_chunks.h"
#include "protocol/request_list.h"
#include "test/helpers/network.h"
#include "test/helpers/test_main_thread.h"
#include "torrent/data/block_list.h"
#include "torrent/exceptions.h"
#include "torrent/peer/peer_info.h"
#include "torrent/utils/functional.h"
#include "utils/instrumentation.h"

CPPUNIT_TEST_SUITE_REGISTRATION(TestRequestList);

static uint32_t
chunk_index_size([[maybe_unused]] uint32_t index) {
  return 1 << 10;
}

static void
transfer_list_void() {
  // std::cout << "list_void" << std::endl;
}

static void
transfer_list_completed(torrent::TransferList* transfer_list, uint32_t index) {
  torrent::TransferList::iterator itr = transfer_list->find(index);

  // std::cout << "list_completed:" << index << " found: " << (itr != transfer_list->end()) << std::endl;

  CPPUNIT_ASSERT(itr != transfer_list->end());

  transfer_list->erase(itr);
}

struct RequestListGuard {
  RequestListGuard(torrent::RequestList* rl) : request_list(rl) {}
  ~RequestListGuard() {
    if (request_list == nullptr || completed)
      return;

    request_list->clear();
    request_list->delegator()->transfer_list()->clear();
  }

  bool                  completed{false};
  torrent::RequestList* request_list;
};

#define SETUP_DELEGATOR(fpc_prefix)                                     \
  auto delegator = std::make_unique<torrent::Delegator>();              \
  delegator->slot_chunk_find() = std::bind(&fpc_prefix ## _find_peer_chunk, std::placeholders::_1); \
  delegator->slot_chunk_size() = std::bind(&chunk_index_size, std::placeholders::_1); \
  delegator->slot_memory_short() = [] { return false; };                \
  delegator->transfer_list()->slot_canceled()  = std::bind(&transfer_list_void); \
  delegator->transfer_list()->slot_queued()    = std::bind(&transfer_list_void); \
  delegator->transfer_list()->slot_completed() = std::bind(&transfer_list_completed, delegator->transfer_list(), std::placeholders::_1); \
  delegator->transfer_list()->slot_corrupt()   = std::bind(&transfer_list_void);

// Set bitfield size...
#define SETUP_PEER_CHUNKS()                                             \
  auto peer_info = std::make_unique<torrent::PeerInfo>(wrap_ai_get_first_sa("1.2.3.4", "5000").get()); \
  auto peer_chunks = std::make_unique<torrent::PeerChunks>();           \
  peer_chunks->set_peer_info(peer_info.get());

#define SETUP_REQUEST_LIST()                                    \
  auto request_list = std::make_unique<torrent::RequestList>(); \
  RequestListGuard request_list_guard(request_list.get());      \
  request_list->set_delegator(delegator.get());                 \
  request_list->set_peer_chunks(peer_chunks.get());

#define SETUP_ALL(fpc_prefix)                       \
  auto test_main_thread = TestMainThread::create(); \
  test_main_thread->init_thread();                  \
  test_main_thread->test_set_cached_time(0s);       \
  SETUP_DELEGATOR(basic);                           \
  SETUP_PEER_CHUNKS();                              \
  SETUP_REQUEST_LIST();

#define SETUP_ALL_WITH_3(fpc_prefix)                \
  SETUP_ALL(fpc_prefix);                            \
  auto pieces = request_list->delegate(3);          \
  CPPUNIT_ASSERT(pieces.size() == 3);               \
  const torrent::Piece* piece_1 = pieces[0];        \
  const torrent::Piece* piece_2 = pieces[1];        \
  const torrent::Piece* piece_3 = pieces[2];        \
  CPPUNIT_ASSERT(piece_1 && piece_2 && piece_3);

#define CLEAR_TRANSFERS(fpc_prefix)             \
  delegator->transfer_list()->clear();          \
  request_list_guard.completed = true;

//
//
//

#define VERIFY_QUEUE_SIZES(s_0, s_1, s_2, s_3)                          \
  CPPUNIT_ASSERT(request_list->queued_size() == s_0);                   \
  CPPUNIT_ASSERT(request_list->unordered_size() == s_1);                \
  CPPUNIT_ASSERT(request_list->stalled_size() == s_2);                  \
  CPPUNIT_ASSERT(request_list->choked_size() == s_3);

#define VERIFY_PIECE_IS_LEADER(piece)                                   \
  CPPUNIT_ASSERT(request_list->transfer() != NULL);                     \
  CPPUNIT_ASSERT(request_list->transfer()->is_leader());                \
  CPPUNIT_ASSERT(request_list->transfer()->peer_info() != NULL);        \
  CPPUNIT_ASSERT(request_list->transfer()->peer_info() == peer_info.get());

#define VERIFY_TRANSFER_COUNTER(transfer, count)                        \
  CPPUNIT_ASSERT(transfer != NULL);                                     \
  CPPUNIT_ASSERT(transfer->peer_info() != NULL);                        \
  CPPUNIT_ASSERT(transfer->peer_info()->transfer_counter() == count);


//
// Basic tests:
//

static torrent::ChunkSelector::find_result
basic_find_peer_chunk([[maybe_unused]] torrent::PeerChunks* peerChunk) {
  static int next_index = 0;

  return {static_cast<uint32_t>(next_index++), true};
}

void
TestRequestList::test_basic() {
  SETUP_ALL(basic);

  CPPUNIT_ASSERT(!request_list->is_downloading());
  CPPUNIT_ASSERT(!request_list->is_interested_in_active());

  VERIFY_QUEUE_SIZES(0, 0, 0, 0);

  const uint32_t none = torrent::ProtocolExtension::default_peer_request_queue_size;

  CPPUNIT_ASSERT(request_list->calculate_pipe_size(1024 * 0, none) == 2);
  CPPUNIT_ASSERT(request_list->calculate_pipe_size(1024 * 10, none) == 12);

  CPPUNIT_ASSERT(request_list->transfer() == NULL);
}

// A peer queues a limited number of requests, advertised as "reqq" in the handshake.
// The pipe should never grow beyond that (or the default, for a peer that sent none)
void
TestRequestList::test_pipe_size_limit() {
  SETUP_ALL(basic);

  const uint32_t none = torrent::ProtocolExtension::default_peer_request_queue_size;

  CPPUNIT_ASSERT(request_list->calculate_pipe_size(1024 * 10, none) == 12);
  CPPUNIT_ASSERT(request_list->calculate_pipe_size(1024 * 2400, none) == 498);
  CPPUNIT_ASSERT(request_list->calculate_pipe_size(1024 * 100000, none) == 500);

  CPPUNIT_ASSERT(request_list->calculate_pipe_size(1024 * 100000, 255) == 255);
  CPPUNIT_ASSERT(request_list->calculate_pipe_size(1024 * 10, 255) == 12);

  CPPUNIT_ASSERT(request_list->calculate_pipe_size(1024 * 100000, 2048) == 2048);
  CPPUNIT_ASSERT(request_list->calculate_pipe_size(1024 * 2400, 2048) == 498);

  // Our own 2048 limit on requests from the peer does not cap requests to it.
  CPPUNIT_ASSERT(request_list->calculate_pipe_size(1024 * 100000, 5000) == 5000);
  CPPUNIT_ASSERT(request_list->calculate_pipe_size(1024 * 2400, 5000) == 498);
}

void
TestRequestList::test_selected_priority() {
  SETUP_ALL(basic);

  auto scope_guard = torrent::utils::scope_guard([&]() {
      CLEAR_TRANSFERS();
    });

  delegator->slot_chunk_find() = [](torrent::PeerChunks*) {
    return torrent::ChunkSelector::find_result{0, false};
  };

  auto pieces = request_list->delegate(1);
  CPPUNIT_ASSERT(pieces.size() == 1);

  auto itr = delegator->transfer_list()->find(0);
  CPPUNIT_ASSERT(itr != delegator->transfer_list()->end());
  CPPUNIT_ASSERT((*itr)->priority() == torrent::PRIORITY_NORMAL);

  request_list->clear();
}

void
TestRequestList::test_delegate_memory_short() {
  SETUP_ALL(basic);

  uint32_t next_chunk   = 0;
  bool     memory_short = false;

  delegator->slot_chunk_find()   = [&](torrent::PeerChunks*) { return torrent::ChunkSelector::find_result{next_chunk++, false}; };
  delegator->slot_chunk_size()   = [](uint32_t) { return 3 * torrent::Delegator::block_size; };
  delegator->slot_memory_short() = [&] { return memory_short; };

  auto other_info   = std::make_unique<torrent::PeerInfo>(wrap_ai_get_first_sa("1.2.3.5", "5000").get());
  auto other_chunks = std::make_unique<torrent::PeerChunks>();
  other_chunks->set_peer_info(other_info.get());
  other_chunks->bitfield()->set_size_bits(8);
  other_chunks->bitfield()->allocate();
  other_chunks->bitfield()->set_range(0, 7);

  // Declared after the other peer, as the transfers cleared here still point to it.
  auto scope_guard = torrent::utils::scope_guard([&]() {
      CLEAR_TRANSFERS();
    });

  auto delegate_to_other = [&](uint32_t max_blocks) {
      std::vector<std::pair<uint32_t, uint32_t>> blocks;

      for (auto transfer : delegator->delegate(other_chunks.get(), std::nullopt, max_blocks))
        blocks.emplace_back(transfer->piece().index(), transfer->piece().offset() / torrent::Delegator::block_size);

      return blocks;
    };

  using blocks_type = std::vector<std::pair<uint32_t, uint32_t>>;

  CPPUNIT_ASSERT(request_list->delegate(1).size() == 1);

  // Each peer gets a piece of its own.
  CPPUNIT_ASSERT((delegate_to_other(1) == blocks_type{{1, 0}}));

  // The blocks left in the started pieces come first, a new piece only when there are no more.
  memory_short = true;

  CPPUNIT_ASSERT((delegate_to_other(3) == blocks_type{{0, 1}, {0, 2}, {1, 1}}));
  CPPUNIT_ASSERT((delegate_to_other(2) == blocks_type{{1, 2}, {2, 0}}));
  CPPUNIT_ASSERT(delegator->transfer_list()->size() == 3);

  request_list->clear();
}

void
TestRequestList::test_single_request() {
  SETUP_ALL(basic);

  auto pieces = request_list->delegate(1);
  CPPUNIT_ASSERT(pieces.size() == 1);
  const torrent::Piece* piece = pieces[0];
  // std::cout << piece->index() << ' ' << piece->offset() << ' ' << piece->length() << std::endl;
  // std::cout << peer_info->transfer_counter() << std::endl;

  CPPUNIT_ASSERT(request_list->downloading(*piece));

  VERIFY_PIECE_IS_LEADER(*piece);
  VERIFY_TRANSFER_COUNTER(request_list->transfer(), 1);

  request_list->transfer()->adjust_position(piece->length());

  CPPUNIT_ASSERT(request_list->transfer()->is_finished());

  request_list->finished();

  CPPUNIT_ASSERT(peer_info->transfer_counter() == 0);
}

void
TestRequestList::test_single_canceled() {
  SETUP_ALL(basic);

  auto pieces = request_list->delegate(1);
  CPPUNIT_ASSERT(pieces.size() == 1);
  const torrent::Piece* piece = pieces[0];
  // std::cout << piece->index() << ' ' << piece->offset() << ' ' << piece->length() << std::endl;
  // std::cout << peer_info->transfer_counter() << std::endl;

  CPPUNIT_ASSERT(request_list->downloading(*piece));

  VERIFY_PIECE_IS_LEADER(*piece); // REMOVE
  VERIFY_TRANSFER_COUNTER(request_list->transfer(), 1); // REMOVE

  request_list->transfer()->adjust_position(piece->length() / 2);

  CPPUNIT_ASSERT(!request_list->transfer()->is_finished());

  request_list->skipped();

  // The transfer remains in Block until it gets the block has a
  // transfer trigger finished.

  // TODO: We need to have a way of clearing disowned transfers, then
  // make transfer list delete Block's(?) with those before dtor...

  CPPUNIT_ASSERT(peer_info->transfer_counter() == 0);

  CLEAR_TRANSFERS();
}

void
TestRequestList::test_out_of_order_requests() {
  SETUP_ALL(basic);

#ifdef LT_INSTRUMENTATION
  int64_t queued_added      = torrent::instrumentation_values[torrent::INSTRUMENTATION_TRANSFER_REQUESTS_QUEUED_ADDED].load();
  int64_t queued_moved      = torrent::instrumentation_values[torrent::INSTRUMENTATION_TRANSFER_REQUESTS_QUEUED_MOVED].load();
  int64_t queued_removed    = torrent::instrumentation_values[torrent::INSTRUMENTATION_TRANSFER_REQUESTS_QUEUED_REMOVED].load();
  int64_t queued_total      = torrent::instrumentation_values[torrent::INSTRUMENTATION_TRANSFER_REQUESTS_QUEUED_TOTAL].load();
  int64_t unordered_added   = torrent::instrumentation_values[torrent::INSTRUMENTATION_TRANSFER_REQUESTS_UNORDERED_ADDED].load();
  int64_t unordered_removed = torrent::instrumentation_values[torrent::INSTRUMENTATION_TRANSFER_REQUESTS_UNORDERED_REMOVED].load();
  int64_t unordered_total   = torrent::instrumentation_values[torrent::INSTRUMENTATION_TRANSFER_REQUESTS_UNORDERED_TOTAL].load();
#endif

  auto pieces = request_list->delegate(3);
  CPPUNIT_ASSERT_EQUAL(size_t{3}, pieces.size());
  CPPUNIT_ASSERT(request_list->downloading(*pieces[2]));
  VERIFY_QUEUE_SIZES(0, 2, 0, 0);
  request_list->skipped();
  CPPUNIT_ASSERT(request_list->downloading(*pieces[0]));
  VERIFY_QUEUE_SIZES(0, 1, 0, 0);
  request_list->skipped();
  request_list->clear();

#ifdef LT_INSTRUMENTATION
  CPPUNIT_ASSERT_EQUAL(queued_added + 3, torrent::instrumentation_values[torrent::INSTRUMENTATION_TRANSFER_REQUESTS_QUEUED_ADDED].load());
  CPPUNIT_ASSERT_EQUAL(queued_moved + 2, torrent::instrumentation_values[torrent::INSTRUMENTATION_TRANSFER_REQUESTS_QUEUED_MOVED].load());
  CPPUNIT_ASSERT_EQUAL(queued_removed + 1, torrent::instrumentation_values[torrent::INSTRUMENTATION_TRANSFER_REQUESTS_QUEUED_REMOVED].load());
  CPPUNIT_ASSERT_EQUAL(queued_total, torrent::instrumentation_values[torrent::INSTRUMENTATION_TRANSFER_REQUESTS_QUEUED_TOTAL].load());
  CPPUNIT_ASSERT_EQUAL(unordered_added + 2, torrent::instrumentation_values[torrent::INSTRUMENTATION_TRANSFER_REQUESTS_UNORDERED_ADDED].load());
  CPPUNIT_ASSERT_EQUAL(unordered_removed + 2, torrent::instrumentation_values[torrent::INSTRUMENTATION_TRANSFER_REQUESTS_UNORDERED_REMOVED].load());
  CPPUNIT_ASSERT_EQUAL(unordered_total, torrent::instrumentation_values[torrent::INSTRUMENTATION_TRANSFER_REQUESTS_UNORDERED_TOTAL].load());
#endif
  CLEAR_TRANSFERS();
}

// Blocks that a peer lost, or that failed the hash check, are given out again and in order, also
// when they are before the ones requested last.
void
TestRequestList::test_delegate_returned_blocks() {
  SETUP_ALL(basic);

  constexpr uint32_t num_blocks = 4;

  delegator->slot_chunk_size() = [](uint32_t) { return num_blocks * torrent::Delegator::block_size; };
  delegator->transfer_list()->slot_completed() = [&](uint32_t index) {
    (*delegator->transfer_list()->find(index))->do_all_failed();
  };

  auto other_info   = std::make_unique<torrent::PeerInfo>(wrap_ai_get_first_sa("1.2.3.5", "5000").get());
  auto other_chunks = std::make_unique<torrent::PeerChunks>();
  other_chunks->set_peer_info(other_info.get());

  auto transfers = delegator->delegate(peer_chunks.get(), std::nullopt, num_blocks);
  CPPUNIT_ASSERT_EQUAL(size_t{num_blocks}, transfers.size());

  const auto index = transfers[0]->index();

  delegator->slot_chunk_find() = [](torrent::PeerChunks*) {
    return torrent::ChunkSelector::find_result{torrent::ChunkSelector::invalid_chunk, false};
  };

  for (auto chunks : {peer_chunks.get(), other_chunks.get()}) {
    chunks->bitfield()->set_size_bits(index + 1);
    chunks->bitfield()->allocate();
    chunks->bitfield()->set_all();
  }

  auto requested = [&](torrent::PeerChunks* chunks) {
    std::vector<uint32_t> blocks;

    for (auto transfer : delegator->delegate(chunks, std::nullopt, num_blocks)) {
      blocks.push_back(transfer->piece().offset() / torrent::Delegator::block_size);
      transfers[blocks.back()] = transfer;
    }

    return blocks;
  };

  CPPUNIT_ASSERT(requested(other_chunks.get()) == std::vector<uint32_t>());

  torrent::Block::stalled(transfers[2]);
  CPPUNIT_ASSERT(requested(other_chunks.get()) == std::vector<uint32_t>({2}));

  torrent::Block::release(transfers[3]);
  torrent::Block::release(transfers[0]);
  CPPUNIT_ASSERT(requested(other_chunks.get()) == std::vector<uint32_t>({0, 3}));
  CPPUNIT_ASSERT(requested(other_chunks.get()) == std::vector<uint32_t>());

  for (auto transfer : std::vector<torrent::BlockTransfer*>(transfers)) {
    CPPUNIT_ASSERT(transfer->block()->transfering(transfer));
    transfer->adjust_position(transfer->piece().length());
    delegator->transfer_list()->finished(transfer);
  }

  // The hash check failed. A peer is not asked again for a block it has already sent.
  CPPUNIT_ASSERT(requested(other_chunks.get()) == std::vector<uint32_t>({1}));
  CPPUNIT_ASSERT(requested(peer_chunks.get()) == std::vector<uint32_t>({0, 2, 3}));

  CLEAR_TRANSFERS();
}

void
TestRequestList::test_choke_normal() {
  SETUP_ALL_WITH_3(basic);
  VERIFY_QUEUE_SIZES(3, 0, 0, 0);

  request_list->choked();

  test_main_thread->test_set_cached_time(1s);
  test_main_thread->test_process_events_without_cached_time();
  VERIFY_QUEUE_SIZES(0, 0, 0, 3);

  test_main_thread->test_set_cached_time(1s + 6s);
  test_main_thread->test_process_events_without_cached_time();
  VERIFY_QUEUE_SIZES(0, 0, 0, 0);

  CLEAR_TRANSFERS();
}

void
TestRequestList::test_choke_stalled() {
  SETUP_ALL_WITH_3(basic);
  VERIFY_QUEUE_SIZES(3, 0, 0, 0);

  // A peer that stalls before it chokes leaves the queued and unordered
  // buckets empty, which is the state choked() has to act on.
  request_list->stall_prolonged();
  VERIFY_QUEUE_SIZES(0, 0, 3, 0);

  request_list->choked();

  test_main_thread->test_set_cached_time(1s);
  test_main_thread->test_process_events_without_cached_time();
  VERIFY_QUEUE_SIZES(0, 0, 0, 3);

  test_main_thread->test_set_cached_time(1s + 6s);
  test_main_thread->test_process_events_without_cached_time();
  VERIFY_QUEUE_SIZES(0, 0, 0, 0);

  CLEAR_TRANSFERS();
}

void
TestRequestList::test_choke_unchoke_discard() {
  SETUP_ALL_WITH_3(basic);

  request_list->choked();

  test_main_thread->test_set_cached_time(5s);
  test_main_thread->test_process_events_without_cached_time();
  request_list->unchoked();

  test_main_thread->test_set_cached_time(5s + 5s);
  test_main_thread->test_process_events_without_cached_time();
  VERIFY_QUEUE_SIZES(0, 0, 0, 3);

  test_main_thread->test_set_cached_time(5s + 60s);
  test_main_thread->test_process_events_without_cached_time();
  VERIFY_QUEUE_SIZES(0, 0, 0, 0);

  CLEAR_TRANSFERS();
}

void
TestRequestList::test_choke_unchoke_transfer() {
  SETUP_ALL_WITH_3(basic);

  request_list->choked();
  test_main_thread->test_set_cached_time(5s);
  test_main_thread->test_process_events_without_cached_time();
  request_list->unchoked();

  test_main_thread->test_set_cached_time(5s + 5s);
  test_main_thread->test_process_events_without_cached_time();
  CPPUNIT_ASSERT(request_list->downloading(*piece_1));
  request_list->transfer()->adjust_position(piece_1->length());
  request_list->finished();

  test_main_thread->test_set_cached_time(10s + 50s);
  test_main_thread->test_process_events_without_cached_time();
  CPPUNIT_ASSERT(request_list->downloading(*piece_2));
  request_list->transfer()->adjust_position(piece_2->length());
  request_list->finished();

  test_main_thread->test_set_cached_time(60s + 50s);
  test_main_thread->test_process_events_without_cached_time();
  CPPUNIT_ASSERT(request_list->downloading(*piece_3));
  request_list->transfer()->adjust_position(piece_3->length());
  request_list->finished();

  VERIFY_QUEUE_SIZES(0, 0, 0, 0);

  CLEAR_TRANSFERS();
}

void
TestRequestList::test_rejected_requests() {
  SETUP_ALL_WITH_3(basic);

  CPPUNIT_ASSERT_EQUAL(uint32_t{3}, peer_info->transfer_counter());

  const torrent::Piece rejected_piece = *piece_2;

  CPPUNIT_ASSERT(request_list->rejected(rejected_piece));
  VERIFY_QUEUE_SIZES(2, 0, 0, 0);
  CPPUNIT_ASSERT_EQUAL(uint32_t{2}, peer_info->transfer_counter());

  // The block waits for nobody, so any peer can be asked for it.
  auto* block_list = *delegator->transfer_list()->find(rejected_piece.index());
  CPPUNIT_ASSERT(block_list->begin()->is_stalled());

  // Neither a second reject nor one for a piece never requested changes anything.
  CPPUNIT_ASSERT(!request_list->rejected(rejected_piece));
  CPPUNIT_ASSERT(!request_list->rejected(torrent::Piece(piece_1->index(), 1 << 14, 1 << 10)));
  VERIFY_QUEUE_SIZES(2, 0, 0, 0);

  CPPUNIT_ASSERT(request_list->downloading(*piece_1));
  request_list->skipped();
  CPPUNIT_ASSERT(request_list->downloading(*piece_3));
  request_list->skipped();

  CLEAR_TRANSFERS();
}

void
TestRequestList::test_rejected_unordered_request() {
  SETUP_ALL_WITH_3(basic);

  CPPUNIT_ASSERT(request_list->downloading(*piece_3));
  request_list->skipped();
  VERIFY_QUEUE_SIZES(0, 2, 0, 0);

  CPPUNIT_ASSERT(request_list->rejected(*piece_1));
  VERIFY_QUEUE_SIZES(0, 1, 0, 0);

  // The timer drops the one that is left.
  test_main_thread->test_set_cached_time(61s);
  test_main_thread->test_process_events_without_cached_time();
  VERIFY_QUEUE_SIZES(0, 0, 0, 0);

  CLEAR_TRANSFERS();
}

void
TestRequestList::test_rejected_after_choke() {
  SETUP_ALL_WITH_3(basic);

  request_list->choked();
  VERIFY_QUEUE_SIZES(0, 0, 0, 3);

  // No need to wait for the six seconds of the choked queue.
  CPPUNIT_ASSERT(request_list->rejected(*piece_1));
  CPPUNIT_ASSERT(request_list->rejected(*piece_2));
  CPPUNIT_ASSERT(request_list->rejected(*piece_3));
  VERIFY_QUEUE_SIZES(0, 0, 0, 0);
  CPPUNIT_ASSERT_EQUAL(uint32_t{0}, peer_info->transfer_counter());

  CLEAR_TRANSFERS();
}

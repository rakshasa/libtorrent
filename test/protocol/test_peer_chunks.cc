#include "config.h"

#include "test/protocol/test_peer_chunks.h"

#include <algorithm>
#include <map>
#include <random>
#include <vector>

#include "protocol/peer_chunks.h"
#include "protocol/peer_connection_state.h"

CPPUNIT_TEST_SUITE_REGISTRATION(TestPeerChunks);

using torrent::Piece;

namespace {

constexpr uint32_t block_size = 16 << 10;
constexpr uint32_t chunk_size = 2 << 20;

uint32_t
scan_queue_end(const torrent::PeerChunks& peer_chunks, uint32_t index) {
  uint32_t end = 0;

  for (const auto& p : *peer_chunks.upload_queue())
    if (p.index() == index)
      end = std::max(end, p.offset() + p.length());

  return end;
}

// A peer that sends requests and cancels, and is sent the blocks as PeerConnectionBase does. At most twice the bytes
// sent are preloaded, and only bytes it asked for.
class PreloadPeer {
public:
  void request(uint32_t index, uint32_t offset, uint32_t length = block_size) {
    if (!m_peer_chunks.upload_queue_insert(Piece(index, offset, length)))
      return;

    auto& requested = m_requested[index];
    requested.resize(chunk_size);
    std::fill_n(requested.begin() + offset, length, true);
  }

  void cancel(uint32_t index, uint32_t offset, uint32_t length = block_size) {
    m_peer_chunks.upload_queue_erase(Piece(index, offset, length));
  }

  bool send() {
    if (m_peer_chunks.upload_queue()->empty())
      return false;

    auto index = m_up.piece.index();
    m_up.piece = m_peer_chunks.upload_queue_pop_front();

    if (m_up.piece.index() != index)
      m_up.preload_end = 0;

    auto [offset, length] = m_up.next_preload(std::min(m_peer_chunks.upload_queue_end(m_up.piece), chunk_size));

    m_sent += m_up.piece.length();
    m_preloaded += length;
    m_calls += length != 0;

    CPPUNIT_ASSERT(m_preloaded <= 2 * m_sent);

    auto requested = m_requested[m_up.piece.index()].begin() + offset;
    CPPUNIT_ASSERT(std::all_of(requested, requested + length, [](bool r) { return r; }));

    return true;
  }

  void send_all() {
    while (send())
      ;
  }

  uint64_t sent() const { return m_sent; }
  uint64_t preloaded() const { return m_preloaded; }
  uint32_t calls() const { return m_calls; }

private:
  torrent::PeerChunks                   m_peer_chunks;
  torrent::protocol::StateUp            m_up;
  std::map<uint32_t, std::vector<bool>> m_requested;

  uint64_t m_sent{};
  uint64_t m_preloaded{};
  uint32_t m_calls{};
};

} // namespace

void
TestPeerChunks::test_upload_queue_end_empty() {
  torrent::PeerChunks peer_chunks;

  CPPUNIT_ASSERT_EQUAL(uint32_t{48 << 10}, peer_chunks.upload_queue_end(Piece(3, 32 << 10, 16 << 10)));
}

void
TestPeerChunks::test_upload_queue_end_same_chunk() {
  torrent::PeerChunks peer_chunks;

  peer_chunks.upload_queue_insert(Piece(3, 32 << 10, 16 << 10));
  peer_chunks.upload_queue_insert(Piece(3, 48 << 10, 16 << 10));
  peer_chunks.upload_queue_insert(Piece(3, 64 << 10, 16 << 10));

  CPPUNIT_ASSERT_EQUAL(uint32_t{80 << 10}, peer_chunks.upload_queue_end(Piece(3, 16 << 10, 16 << 10)));
  CPPUNIT_ASSERT_EQUAL(uint32_t{80 << 10}, peer_chunks.upload_queue_end(Piece(3, 32 << 10, 16 << 10)));

  // Not next to the requests, or past them.
  CPPUNIT_ASSERT_EQUAL(uint32_t{16 << 10}, peer_chunks.upload_queue_end(Piece(3, 0, 16 << 10)));
  CPPUNIT_ASSERT_EQUAL(uint32_t{112 << 10}, peer_chunks.upload_queue_end(Piece(3, 96 << 10, 16 << 10)));
}

void
TestPeerChunks::test_upload_queue_end_jump() {
  torrent::PeerChunks peer_chunks;

  peer_chunks.upload_queue_insert(Piece(3, 16 << 10, 16 << 10));
  peer_chunks.upload_queue_insert(Piece(3, 1 << 20, 16 << 10));
  peer_chunks.upload_queue_insert(Piece(3, (1 << 20) + (16 << 10), 16 << 10));

  CPPUNIT_ASSERT_EQUAL(uint32_t{16 << 10}, peer_chunks.upload_queue_end(Piece(3, 0, 16 << 10)));
  CPPUNIT_ASSERT_EQUAL(uint32_t{32 << 10}, peer_chunks.upload_queue_end(Piece(3, 16 << 10, 16 << 10)));
  CPPUNIT_ASSERT_EQUAL(uint32_t{(1 << 20) + (32 << 10)}, peer_chunks.upload_queue_end(Piece(3, 1 << 20, 16 << 10)));
}

void
TestPeerChunks::test_upload_queue_end_other_chunks() {
  torrent::PeerChunks peer_chunks;

  peer_chunks.upload_queue_insert(Piece(3, 16 << 10, 16 << 10));
  peer_chunks.upload_queue_insert(Piece(4, 16 << 10, 16 << 10));
  peer_chunks.upload_queue_insert(Piece(3, 32 << 10, 16 << 10));

  CPPUNIT_ASSERT_EQUAL(uint32_t{48 << 10}, peer_chunks.upload_queue_end(Piece(3, 0, 16 << 10)));
  CPPUNIT_ASSERT_EQUAL(uint32_t{32 << 10}, peer_chunks.upload_queue_end(Piece(4, 0, 16 << 10)));
  CPPUNIT_ASSERT_EQUAL(uint32_t{16 << 10}, peer_chunks.upload_queue_end(Piece(5, 0, 16 << 10)));
}

void
TestPeerChunks::test_upload_queue_end_removed() {
  torrent::PeerChunks peer_chunks;

  peer_chunks.upload_queue_insert(Piece(3, 0, 16 << 10));
  peer_chunks.upload_queue_insert(Piece(3, 16 << 10, 16 << 10));
  peer_chunks.upload_queue_insert(Piece(3, 32 << 10, 16 << 10));
  peer_chunks.upload_queue_insert(Piece(4, 16 << 10, 16 << 10));

  CPPUNIT_ASSERT(!peer_chunks.upload_queue_insert(Piece(3, 32 << 10, 16 << 10)));

  CPPUNIT_ASSERT(peer_chunks.upload_queue_pop_front() == Piece(3, 0, 16 << 10));
  CPPUNIT_ASSERT_EQUAL(uint32_t{48 << 10}, peer_chunks.upload_queue_end(Piece(3, 0, 16 << 10)));

  // Removing the end while a request of the chunk remains resets it.
  CPPUNIT_ASSERT(peer_chunks.upload_queue_erase(Piece(3, 32 << 10, 16 << 10)));
  CPPUNIT_ASSERT_EQUAL(uint32_t{16 << 10}, peer_chunks.upload_queue_end(Piece(3, 0, 16 << 10)));

  CPPUNIT_ASSERT(!peer_chunks.upload_queue_erase(Piece(3, 32 << 10, 16 << 10)));

  peer_chunks.upload_queue_insert(Piece(3, 32 << 10, 16 << 10));
  CPPUNIT_ASSERT_EQUAL(uint32_t{48 << 10}, peer_chunks.upload_queue_end(Piece(3, 16 << 10, 16 << 10)));

  peer_chunks.upload_queue_clear();
  CPPUNIT_ASSERT_EQUAL(uint32_t{32 << 10}, peer_chunks.upload_queue_end(Piece(3, 16 << 10, 16 << 10)));
  CPPUNIT_ASSERT_EQUAL(uint32_t{16 << 10}, peer_chunks.upload_queue_end(Piece(4, 0, 16 << 10)));
}

// A peer that asks for the blocks of a few chunks in order, as the upload queue is sent.
void
TestPeerChunks::test_upload_queue_end_in_order() {
  torrent::PeerChunks peer_chunks;

  uint32_t next[3]{};

  for (int i = 0; i < 2000; i++) {
    uint32_t index = i % 7 == 0 ? 2 : (i % 3 == 0 ? 1 : 0);

    if (next[index] < (4 << 20)) {
      peer_chunks.upload_queue_insert(Piece(index, next[index], 16 << 10));
      next[index] += 16 << 10;
    }

    if (i % 2 == 0 && !peer_chunks.upload_queue()->empty()) {
      auto piece = peer_chunks.upload_queue_pop_front();

      CPPUNIT_ASSERT_EQUAL(std::max(scan_queue_end(peer_chunks, piece.index()), piece.offset() + piece.length()),
                           peer_chunks.upload_queue_end(piece));
    }
  }
}

void
TestPeerChunks::test_preload_in_order() {
  PreloadPeer peer;

  for (uint32_t index = 0; index < 8; index++) {
    for (uint32_t offset = 0; offset < chunk_size; offset += block_size)
      peer.request(index, offset);

    peer.send_all();
  }

  // Everything is preloaded once. The first chunk takes a few calls, 32 KiB and up, the others one each.
  CPPUNIT_ASSERT_EQUAL(uint64_t{8 * chunk_size}, peer.sent());
  CPPUNIT_ASSERT_EQUAL(peer.sent(), peer.preloaded());
  CPPUNIT_ASSERT(peer.calls() <= 16);
}

// The start and the end of every chunk.
void
TestPeerChunks::test_preload_chunk_ends() {
  PreloadPeer peer;

  for (uint32_t index = 0; index < 64; index++) {
    peer.request(index, 0);
    peer.request(index, chunk_size - block_size);
  }

  peer.send_all();

  CPPUNIT_ASSERT_EQUAL(uint64_t{64 * 2 * block_size}, peer.sent());
  CPPUNIT_ASSERT_EQUAL(peer.sent(), peer.preloaded());
}

// Whole chunks, cancelled after the first block.
void
TestPeerChunks::test_preload_cancelled() {
  PreloadPeer peer;

  for (uint32_t index = 0; index < 64; index++) {
    for (uint32_t offset = 0; offset < chunk_size; offset += block_size)
      peer.request(index, offset);

    peer.send();

    for (uint32_t offset = block_size; offset < chunk_size; offset += block_size)
      peer.cancel(index, offset);
  }

  CPPUNIT_ASSERT_EQUAL(uint64_t{64 * block_size}, peer.sent());
  CPPUNIT_ASSERT_EQUAL(2 * peer.sent(), peer.preloaded());
}

// Overlapping requests, so that many bytes are requested, and the end of the chunk.
void
TestPeerChunks::test_preload_overlapping() {
  PreloadPeer peer;

  for (uint32_t index = 0; index < 64; index++) {
    peer.request(index, 0);

    for (uint32_t i = 1; i < 32; i++)
      peer.request(index, i, 128 << 10);

    peer.request(index, chunk_size - block_size);
    peer.send();

    for (uint32_t i = 1; i < 32; i++)
      peer.cancel(index, i, 128 << 10);

    peer.send();
  }

  CPPUNIT_ASSERT_EQUAL(uint64_t{64 * 2 * block_size}, peer.sent());
}

// Small requests with holes between them, changing chunk every time.
void
TestPeerChunks::test_preload_small_requests() {
  PreloadPeer peer;

  for (uint32_t offset = 0; offset < chunk_size; offset += 100 << 10)
    for (uint32_t index = 0; index < 16; index++)
      peer.request(index, offset, 1);

  peer.send_all();

  CPPUNIT_ASSERT_EQUAL(peer.sent(), peer.preloaded());
}

// The first block of a connection, for a peer that reconnects.
void
TestPeerChunks::test_preload_reconnects() {
  for (uint32_t index = 0; index < 16; index++) {
    PreloadPeer peer;

    for (uint32_t offset = 0; offset < chunk_size; offset += block_size)
      peer.request(index, offset);

    peer.send();
    CPPUNIT_ASSERT_EQUAL(uint64_t{2 * block_size}, peer.preloaded());
  }
}

// Any order of requests, cancels and sends, in all sizes.
void
TestPeerChunks::test_preload_any_order() {
  PreloadPeer  peer;
  std::mt19937 rng(1);

  uint32_t offset{};

  for (int i = 0; i < 20000; i++) {
    uint32_t length = rng() % 2 == 0 ? block_size : 1 + rng() % (128 << 10);

    // Half of the requests follow the last one.
    if (rng() % 2 == 0 || offset + length > chunk_size)
      offset = rng() % (chunk_size - length + 1);

    switch (rng() % 4) {
    case 0:
      peer.send();
      break;
    case 1:
      peer.cancel(rng() % 4, offset, length);
      break;
    default:
      peer.request(rng() % 4, offset, length);
      offset += length;
      break;
    }
  }

  peer.send_all();
}

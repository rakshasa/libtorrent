#include "config.h"

#include "test/protocol/test_peer_chunks.h"

#include <algorithm>
#include <random>

#include "protocol/peer_chunks.h"

CPPUNIT_TEST_SUITE_REGISTRATION(TestPeerChunks);

using torrent::Piece;

namespace {

uint32_t
scan_queue_end(const torrent::PeerChunks& peer_chunks, uint32_t index) {
  uint32_t end = 0;

  for (const auto& p : *peer_chunks.upload_queue())
    if (p.index() == index)
      end = std::max(end, p.offset() + p.length());

  return end;
}

uint32_t
scan_queue_length(const torrent::PeerChunks& peer_chunks, uint32_t index) {
  uint32_t length = 0;

  for (const auto& p : *peer_chunks.upload_queue())
    if (p.index() == index)
      length += p.length();

  return length;
}

} // namespace

void
TestPeerChunks::test_upload_queue_end_empty() {
  torrent::PeerChunks peer_chunks;

  CPPUNIT_ASSERT_EQUAL(uint32_t{0}, peer_chunks.upload_queue_end(3));
}

void
TestPeerChunks::test_upload_queue_end_same_chunk() {
  torrent::PeerChunks peer_chunks;

  peer_chunks.upload_queue_insert(Piece(3, 96 << 10, 16 << 10));
  peer_chunks.upload_queue_insert(Piece(3, 80 << 10, 16 << 10));
  peer_chunks.upload_queue_insert(Piece(3, 32 << 10, 16 << 10));

  CPPUNIT_ASSERT_EQUAL(uint32_t{112 << 10}, peer_chunks.upload_queue_end(3));
}

void
TestPeerChunks::test_upload_queue_end_other_chunks() {
  torrent::PeerChunks peer_chunks;

  peer_chunks.upload_queue_insert(Piece(3, 80 << 10, 16 << 10));
  peer_chunks.upload_queue_insert(Piece(4, 0, 16 << 10));
  peer_chunks.upload_queue_insert(Piece(2, 1 << 20, 16 << 10));
  peer_chunks.upload_queue_insert(Piece(4, 16 << 20, 16 << 10));

  CPPUNIT_ASSERT_EQUAL(uint32_t{96 << 10}, peer_chunks.upload_queue_end(3));
  CPPUNIT_ASSERT_EQUAL(uint32_t{(16 << 20) + (16 << 10)}, peer_chunks.upload_queue_end(4));
  CPPUNIT_ASSERT_EQUAL(uint32_t{(1 << 20) + (16 << 10)}, peer_chunks.upload_queue_end(2));
  CPPUNIT_ASSERT_EQUAL(uint32_t{0}, peer_chunks.upload_queue_end(5));
}

void
TestPeerChunks::test_upload_queue_end_removed() {
  torrent::PeerChunks peer_chunks;

  peer_chunks.upload_queue_insert(Piece(3, 0, 16 << 10));
  peer_chunks.upload_queue_insert(Piece(3, 16 << 10, 16 << 10));
  peer_chunks.upload_queue_insert(Piece(3, 32 << 10, 16 << 10));
  peer_chunks.upload_queue_insert(Piece(4, 0, 16 << 10));

  // A duplicate request is not queued, so it is not counted.
  CPPUNIT_ASSERT(!peer_chunks.upload_queue_insert(Piece(3, 32 << 10, 16 << 10)));

  CPPUNIT_ASSERT(peer_chunks.upload_queue_pop_front() == Piece(3, 0, 16 << 10));
  CPPUNIT_ASSERT_EQUAL(uint32_t{48 << 10}, peer_chunks.upload_queue_end(3));

  // Removing the end while a request of the chunk remains resets it.
  CPPUNIT_ASSERT(peer_chunks.upload_queue_erase(Piece(3, 32 << 10, 16 << 10)));
  CPPUNIT_ASSERT_EQUAL(uint32_t{0}, peer_chunks.upload_queue_end(3));

  CPPUNIT_ASSERT(!peer_chunks.upload_queue_erase(Piece(3, 32 << 10, 16 << 10)));

  peer_chunks.upload_queue_insert(Piece(3, 64 << 10, 16 << 10));
  CPPUNIT_ASSERT_EQUAL(uint32_t{80 << 10}, peer_chunks.upload_queue_end(3));

  CPPUNIT_ASSERT(peer_chunks.upload_queue_erase(Piece(3, 16 << 10, 16 << 10)));
  CPPUNIT_ASSERT(peer_chunks.upload_queue_erase(Piece(3, 64 << 10, 16 << 10)));
  CPPUNIT_ASSERT_EQUAL(uint32_t{0}, peer_chunks.upload_queue_end(3));
  CPPUNIT_ASSERT_EQUAL(uint32_t{16 << 10}, peer_chunks.upload_queue_end(4));

  peer_chunks.upload_queue_clear();
  CPPUNIT_ASSERT_EQUAL(uint32_t{0}, peer_chunks.upload_queue_end(4));

  peer_chunks.upload_queue_insert(Piece(4, 32 << 10, 16 << 10));
  CPPUNIT_ASSERT_EQUAL(uint32_t{48 << 10}, peer_chunks.upload_queue_end(4));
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

    if (i % 2 == 0 && !peer_chunks.upload_queue()->empty())
      peer_chunks.upload_queue_pop_front();

    for (uint32_t j = 0; j < 3; j++) {
      CPPUNIT_ASSERT_EQUAL(scan_queue_end(peer_chunks, j), peer_chunks.upload_queue_end(j));
      CPPUNIT_ASSERT_EQUAL(scan_queue_length(peer_chunks, j), peer_chunks.upload_queue_length(j));
    }
  }
}

// Any order of requests, cancels, sends and chokes: the cached end is 0 or the end of a queued
// request of that chunk, never past the last one.
void
TestPeerChunks::test_upload_queue_end_any_order() {
  torrent::PeerChunks peer_chunks;
  std::mt19937        rng(1);

  for (int i = 0; i < 20000; i++) {
    Piece piece(rng() % 4, (rng() % 16) << 14, 16 << 10);

    switch (rng() % 8) {
    case 0:
    case 1:
    case 2:
      peer_chunks.upload_queue_insert(piece);
      break;
    case 3:
      peer_chunks.upload_queue_erase(piece);
      break;
    case 4:
    case 5:
      if (!peer_chunks.upload_queue()->empty())
        peer_chunks.upload_queue_pop_front();
      break;
    case 6:
      if (rng() % 50 == 0)
        peer_chunks.upload_queue_clear();
      break;
    default:
      break;
    }

    for (uint32_t index = 0; index < 4; index++) {
      auto end  = peer_chunks.upload_queue_end(index);
      auto scan = scan_queue_end(peer_chunks, index);

      CPPUNIT_ASSERT(end <= scan);
      CPPUNIT_ASSERT_EQUAL(scan_queue_length(peer_chunks, index), peer_chunks.upload_queue_length(index));

      if (end != 0) {
        auto& queue = *peer_chunks.upload_queue();
        CPPUNIT_ASSERT(std::any_of(queue.begin(), queue.end(), [&](auto& p) { return p.index() == index && p.offset() + p.length() == end; }));
      }
    }
  }
}

void
TestPeerChunks::test_upload_queue_length() {
  torrent::PeerChunks peer_chunks;

  CPPUNIT_ASSERT_EQUAL(uint32_t{0}, peer_chunks.upload_queue_length(3));

  peer_chunks.upload_queue_insert(Piece(3, 0, 16 << 10));
  peer_chunks.upload_queue_insert(Piece(3, 16 << 10, 16 << 10));
  peer_chunks.upload_queue_insert(Piece(3, 8 << 20, 16 << 10));
  peer_chunks.upload_queue_insert(Piece(4, 0, 1 << 17));

  CPPUNIT_ASSERT_EQUAL(uint32_t{48 << 10}, peer_chunks.upload_queue_length(3));
  CPPUNIT_ASSERT_EQUAL(uint32_t{(8 << 20) + (16 << 10)}, peer_chunks.upload_queue_end(3));
  CPPUNIT_ASSERT_EQUAL(uint32_t{1 << 17}, peer_chunks.upload_queue_length(4));

  peer_chunks.upload_queue_pop_front();
  CPPUNIT_ASSERT_EQUAL(uint32_t{32 << 10}, peer_chunks.upload_queue_length(3));

  // The jump filled in from behind.
  peer_chunks.upload_queue_insert(Piece(3, 32 << 10, 16 << 10));
  CPPUNIT_ASSERT_EQUAL(uint32_t{48 << 10}, peer_chunks.upload_queue_length(3));
  CPPUNIT_ASSERT_EQUAL(uint32_t{(8 << 20) + (16 << 10)}, peer_chunks.upload_queue_end(3));

  CPPUNIT_ASSERT(peer_chunks.upload_queue_erase(Piece(3, 8 << 20, 16 << 10)));
  CPPUNIT_ASSERT_EQUAL(uint32_t{32 << 10}, peer_chunks.upload_queue_length(3));

  peer_chunks.upload_queue_clear();
  CPPUNIT_ASSERT_EQUAL(uint32_t{0}, peer_chunks.upload_queue_length(3));
  CPPUNIT_ASSERT_EQUAL(uint32_t{0}, peer_chunks.upload_queue_length(4));
}

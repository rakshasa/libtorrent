#include "config.h"

#include "test/protocol/test_peer_chunks.h"

#include "protocol/peer_chunks.h"

CPPUNIT_TEST_SUITE_REGISTRATION(TestPeerChunks);

using torrent::Piece;

void
TestPeerChunks::test_upload_queue_end_empty() {
  torrent::PeerChunks peer_chunks;

  CPPUNIT_ASSERT_EQUAL(uint32_t{(64 << 10) + (16 << 10)}, peer_chunks.upload_queue_end(Piece(3, 64 << 10, 16 << 10)));
}

void
TestPeerChunks::test_upload_queue_end_same_chunk() {
  torrent::PeerChunks peer_chunks;

  peer_chunks.upload_queue()->insert_back(Piece(3, 96 << 10, 16 << 10));
  peer_chunks.upload_queue()->insert_back(Piece(3, 80 << 10, 16 << 10));
  peer_chunks.upload_queue()->insert_back(Piece(3, 32 << 10, 16 << 10));

  CPPUNIT_ASSERT_EQUAL(uint32_t{112 << 10}, peer_chunks.upload_queue_end(Piece(3, 64 << 10, 16 << 10)));
}

void
TestPeerChunks::test_upload_queue_end_other_chunks() {
  torrent::PeerChunks peer_chunks;

  peer_chunks.upload_queue()->insert_back(Piece(3, 80 << 10, 16 << 10));
  peer_chunks.upload_queue()->insert_back(Piece(4, 0, 16 << 10));
  peer_chunks.upload_queue()->insert_back(Piece(2, 1 << 20, 16 << 10));
  peer_chunks.upload_queue()->insert_back(Piece(4, 16 << 20, 16 << 10));

  CPPUNIT_ASSERT_EQUAL(uint32_t{96 << 10}, peer_chunks.upload_queue_end(Piece(3, 64 << 10, 16 << 10)));
}

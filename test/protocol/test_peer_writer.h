#ifndef LIBTORRENT_TEST_PROTOCOL_TEST_PEER_WRITER_H
#define LIBTORRENT_TEST_PROTOCOL_TEST_PEER_WRITER_H

#include <functional>
#include <memory>

#include "protocol/encryption_info.h"
#include "test/helpers/test_main_thread.h"
#include "torrent/system/thread_pool.h"

class TestPeerWriter : public TestFixtureWithMainThread {
  CPPUNIT_TEST_SUITE(TestPeerWriter);

  CPPUNIT_TEST(test_messages_and_blocks);
  CPPUNIT_TEST(test_messages_go_ahead_of_unstarted_blocks);
  CPPUNIT_TEST(test_full_socket);
  CPPUNIT_TEST(test_quota);
  CPPUNIT_TEST(test_block_of_several_ranges);
  CPPUNIT_TEST(test_encrypted);
  CPPUNIT_TEST(test_waits_for_read);
  CPPUNIT_TEST(test_blocks_returned_while_waiting_for_read);
  CPPUNIT_TEST(test_many_reads);
  CPPUNIT_TEST(test_cancel_block);
  CPPUNIT_TEST(test_cancel_block_waiting_for_read);
  CPPUNIT_TEST(test_withdraw_blocks);
  CPPUNIT_TEST(test_stop_returns_blocks);
  CPPUNIT_TEST(test_peer_closes);
  CPPUNIT_TEST(test_many_writers);
  CPPUNIT_TEST(test_worthwhile);

  CPPUNIT_TEST_SUITE_END();

public:
  void setUp() override;
  void tearDown() override;

  void test_messages_and_blocks();
  void test_messages_go_ahead_of_unstarted_blocks();
  void test_full_socket();
  void test_quota();
  void test_block_of_several_ranges();
  void test_encrypted();
  void test_waits_for_read();
  void test_blocks_returned_while_waiting_for_read();
  void test_many_reads();
  void test_cancel_block();
  void test_cancel_block_waiting_for_read();
  void test_withdraw_blocks();
  void test_stop_returns_blocks();
  void test_peer_closes();
  void test_many_writers();
  void test_worthwhile();

private:
  struct Connection;

  std::unique_ptr<Connection> connect(const torrent::EncryptionInfo& encryption = {});

  bool                poll_until_true(const std::function<bool()>& test_function);
  bool                receive(Connection& connection, size_t size);

  std::unique_ptr<torrent::system::ThreadPool> m_pool;
};

#endif

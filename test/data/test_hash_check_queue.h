#ifndef TEST_DATA_HASH_CHECK_QUEUE_H
#define TEST_DATA_HASH_CHECK_QUEUE_H

#include <map>
#include <string>
#include <vector>

#include "data/hash_queue_node.h"
#include "data/hash_check_queue.h"
#include "helpers/test_main_thread.h"

class test_hash_check_queue : public TestFixtureWithMainAndDiskThread {
  CPPUNIT_TEST_SUITE(test_hash_check_queue);

  CPPUNIT_TEST(test_single);
  CPPUNIT_TEST(test_merkle);
  CPPUNIT_TEST(test_sha256);
  CPPUNIT_TEST(test_multiple);
  CPPUNIT_TEST(test_erase);

  CPPUNIT_TEST(test_thread_interrupt);

  CPPUNIT_TEST_SUITE_END();

public:
  void test_single();
  void test_merkle();
  void test_sha256();
  void test_multiple();
  void test_erase();

  void test_thread_interrupt();
};

typedef std::map<int, std::string> done_chunks_type;
typedef std::vector<torrent::ChunkHandle> handle_list;

std::string hash_for_index(uint32_t index);

bool verify_hash(const done_chunks_type* done_chunks, int index, const std::string& hash);

#endif // TEST_DATA_HASH_CHECK_QUEUE_H

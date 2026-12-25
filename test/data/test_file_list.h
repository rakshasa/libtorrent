#include "helpers/test_fixture.h"

class test_file_list : public test_fixture {
  CPPUNIT_TEST_SUITE(test_file_list);

  CPPUNIT_TEST(test_initialize_rejects_max_u64);
  CPPUNIT_TEST(test_initialize_rejects_wrap_boundary);
  CPPUNIT_TEST(test_initialize_rejects_just_below_wrap_boundary);

  CPPUNIT_TEST(test_chunk_request_size_without_padding);
  CPPUNIT_TEST(test_chunk_request_size_skips_padding_blocks);
  CPPUNIT_TEST(test_chunk_request_size_only_padding);
  CPPUNIT_TEST(test_chunk_request_size_padding_inside_chunk);
  CPPUNIT_TEST(test_chunk_request_size_follows_file_changes);

  CPPUNIT_TEST(test_split_chunk_aligned);

  CPPUNIT_TEST_SUITE_END();

public:
  void test_initialize_rejects_max_u64();
  void test_initialize_rejects_wrap_boundary();
  void test_initialize_rejects_just_below_wrap_boundary();

  void test_chunk_request_size_without_padding();
  void test_chunk_request_size_skips_padding_blocks();
  void test_chunk_request_size_only_padding();
  void test_chunk_request_size_padding_inside_chunk();
  void test_chunk_request_size_follows_file_changes();

  void test_split_chunk_aligned();
};

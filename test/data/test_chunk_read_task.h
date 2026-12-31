#include "test/helpers/test_main_thread.h"

class TestChunkReadTask : public TestFixtureWithMainThread {
  CPPUNIT_TEST_SUITE(TestChunkReadTask);

  CPPUNIT_TEST(test_reads_file_into_memory);
  CPPUNIT_TEST(test_cancelled_before_it_is_read);
  CPPUNIT_TEST(test_cancelled_while_it_is_run);
  CPPUNIT_TEST(test_result_after_pool_is_deleted);
  CPPUNIT_TEST(test_chunk_unmapped_while_being_read);

  CPPUNIT_TEST_SUITE_END();

public:
  void test_reads_file_into_memory();
  void test_cancelled_before_it_is_read();
  void test_cancelled_while_it_is_run();
  void test_result_after_pool_is_deleted();
  void test_chunk_unmapped_while_being_read();
};

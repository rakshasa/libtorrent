#include "test/helpers/test_main_thread.h"

class TestChunkReadTask : public TestFixtureWithMainThread {
  CPPUNIT_TEST_SUITE(TestChunkReadTask);

  CPPUNIT_TEST(test_reads_file_into_memory);
  CPPUNIT_TEST(test_cancelled_task_does_not_call_slot);
  CPPUNIT_TEST(test_cancelled_while_being_read);
  CPPUNIT_TEST(test_cancelled_by_slot);
  CPPUNIT_TEST(test_add_task_in_slot);
  CPPUNIT_TEST(test_stop_threads_in_slot);
  CPPUNIT_TEST(test_deleted_by_pool);
  CPPUNIT_TEST(test_received_after_pool_is_deleted);
  CPPUNIT_TEST(test_chunk_unmapped_while_being_read);

  CPPUNIT_TEST_SUITE_END();

public:
  void test_reads_file_into_memory();
  void test_cancelled_task_does_not_call_slot();
  void test_cancelled_while_being_read();
  void test_cancelled_by_slot();
  void test_add_task_in_slot();
  void test_stop_threads_in_slot();
  void test_deleted_by_pool();
  void test_received_after_pool_is_deleted();
  void test_chunk_unmapped_while_being_read();
};

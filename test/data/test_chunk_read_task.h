#include "test/helpers/test_main_thread.h"

class TestChunkReadTask : public TestFixtureWithMainThread {
  CPPUNIT_TEST_SUITE(TestChunkReadTask);

  CPPUNIT_TEST(test_reads_file_into_memory);
  CPPUNIT_TEST(test_calls_when_read_without_the_main_thread);
  CPPUNIT_TEST(test_cancelled_task_does_not_call_slot);
  CPPUNIT_TEST(test_chunk_unmapped_while_being_read);

  CPPUNIT_TEST_SUITE_END();

public:
  void setUp() override;

  void test_reads_file_into_memory();
  void test_calls_when_read_without_the_main_thread();
  void test_cancelled_task_does_not_call_slot();
  void test_chunk_unmapped_while_being_read();
};

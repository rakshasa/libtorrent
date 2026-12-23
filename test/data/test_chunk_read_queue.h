#include "test/helpers/test_main_thread.h"

class TestChunkReadQueue : public TestFixtureWithMainThread {
  CPPUNIT_TEST_SUITE(TestChunkReadQueue);

  CPPUNIT_TEST(test_reads_file_into_memory);
  CPPUNIT_TEST(test_cancelled_request_does_not_call_slot);
  CPPUNIT_TEST(test_slot_may_cancel_its_own_request);
  CPPUNIT_TEST(test_chunk_unmapped_while_being_read);
  CPPUNIT_TEST(test_more_requests_than_threads);

  CPPUNIT_TEST_SUITE_END();

public:
  void test_reads_file_into_memory();
  void test_cancelled_request_does_not_call_slot();
  void test_slot_may_cancel_its_own_request();
  void test_chunk_unmapped_while_being_read();
  void test_more_requests_than_threads();
};

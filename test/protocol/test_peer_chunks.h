#include "test/helpers/test_fixture.h"

class TestPeerChunks : public test_fixture {
  CPPUNIT_TEST_SUITE(TestPeerChunks);

  CPPUNIT_TEST(test_upload_queue_end_empty);
  CPPUNIT_TEST(test_upload_queue_end_same_chunk);
  CPPUNIT_TEST(test_upload_queue_end_other_chunks);
  CPPUNIT_TEST(test_upload_queue_end_removed);
  CPPUNIT_TEST(test_upload_queue_end_in_order);
  CPPUNIT_TEST(test_upload_queue_end_any_order);
  CPPUNIT_TEST(test_upload_queue_length);

  CPPUNIT_TEST_SUITE_END();

public:
  void test_upload_queue_end_empty();
  void test_upload_queue_end_same_chunk();
  void test_upload_queue_end_other_chunks();
  void test_upload_queue_end_removed();
  void test_upload_queue_end_in_order();
  void test_upload_queue_end_any_order();
  void test_upload_queue_length();
};

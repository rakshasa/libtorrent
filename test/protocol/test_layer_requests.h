#include "test/helpers/test_main_thread.h"

class test_layer_requests : public TestFixtureWithMainThread {
  CPPUNIT_TEST_SUITE(test_layer_requests);

  CPPUNIT_TEST(test_all_received);
  CPPUNIT_TEST(test_same_root);
  CPPUNIT_TEST(test_invalid_hashes);
  CPPUNIT_TEST(test_invalid_padding);
  CPPUNIT_TEST(test_peer_chunks);
  CPPUNIT_TEST(test_no_answer);

  CPPUNIT_TEST_SUITE_END();

public:
  void test_all_received();
  void test_same_root();
  void test_invalid_hashes();
  void test_invalid_padding();
  void test_peer_chunks();
  void test_no_answer();
};

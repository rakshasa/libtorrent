#include "test/helpers/test_fixture.h"

class TestRequestList : public test_fixture {
  CPPUNIT_TEST_SUITE(TestRequestList);

  CPPUNIT_TEST(test_basic);
  CPPUNIT_TEST(test_pipe_size_limit);
  CPPUNIT_TEST(test_selected_priority);
  CPPUNIT_TEST(test_delegate_memory_short);
  CPPUNIT_TEST(test_single_request);
  CPPUNIT_TEST(test_single_canceled);
  CPPUNIT_TEST(test_out_of_order_requests);
  CPPUNIT_TEST(test_delegate_returned_blocks);

  CPPUNIT_TEST(test_choke_normal);
  CPPUNIT_TEST(test_choke_stalled);
  CPPUNIT_TEST(test_choke_unchoke_discard);
  CPPUNIT_TEST(test_choke_unchoke_transfer);

  CPPUNIT_TEST(test_rejected_requests);
  CPPUNIT_TEST(test_rejected_unordered_request);
  CPPUNIT_TEST(test_rejected_after_choke);

  CPPUNIT_TEST_SUITE_END();

public:
  void test_basic();
  void test_pipe_size_limit();
  void test_selected_priority();
  void test_delegate_memory_short();

  void test_single_request();
  void test_single_canceled();
  void test_out_of_order_requests();
  void test_delegate_returned_blocks();

  void test_choke_normal();
  void test_choke_stalled();
  void test_choke_unchoke_discard();
  void test_choke_unchoke_transfer();

  void test_rejected_requests();
  void test_rejected_unordered_request();
  void test_rejected_after_choke();
};

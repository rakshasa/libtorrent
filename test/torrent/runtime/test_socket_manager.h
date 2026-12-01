#include "helpers/test_main_thread.h"

class test_socket_manager : public TestFixtureWithMainThread {
  CPPUNIT_TEST_SUITE(test_socket_manager);

  CPPUNIT_TEST(test_basic);
  CPPUNIT_TEST(test_adjust_allocation_over_budget);
  CPPUNIT_TEST(test_adjust_allocation_staged_min_alloc);
  CPPUNIT_TEST(test_open_event_or_cleanup_empty_cleanup);

  CPPUNIT_TEST_SUITE_END();

public:
  void tearDown() override;

  void test_basic();
  void test_adjust_allocation_over_budget();
  void test_adjust_allocation_staged_min_alloc();
  void test_open_event_or_cleanup_empty_cleanup();
};

#include "helpers/test_main_thread.h"

class test_tracker_quick_shutdown : public TestFixtureWithMainThread {
  CPPUNIT_TEST_SUITE(test_tracker_quick_shutdown);
  CPPUNIT_TEST(test_before_tracker_thread);
  CPPUNIT_TEST_SUITE_END();

public:
  void test_before_tracker_thread();
};

class test_tracker_udp : public TestFixtureWithMainNetTrackerThread {
  CPPUNIT_TEST_SUITE(test_tracker_udp);
  CPPUNIT_TEST(test_bind_address_change_reports_failure);
  CPPUNIT_TEST(test_quick_shutdown);
  CPPUNIT_TEST_SUITE_END();

public:
  void test_bind_address_change_reports_failure();
  void test_quick_shutdown();
};

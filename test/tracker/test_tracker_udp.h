#include "helpers/test_main_thread.h"

class test_tracker_udp : public TestFixtureWithMainNetTrackerThread {
  CPPUNIT_TEST_SUITE(test_tracker_udp);
  CPPUNIT_TEST(test_quick_shutdown);
  CPPUNIT_TEST(test_quick_shutdown_stopped);
  CPPUNIT_TEST_SUITE_END();

public:
  void test_quick_shutdown();
  void test_quick_shutdown_stopped();
};

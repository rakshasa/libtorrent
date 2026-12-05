#include "helpers/test_main_thread.h"

class test_udp_router : public TestFixtureWithMainNetTrackerThread {
  CPPUNIT_TEST_SUITE(test_udp_router);
  CPPUNIT_TEST(test_random_engine_state);
  CPPUNIT_TEST(test_random_engine_seeding);
  CPPUNIT_TEST(test_timeout_callback);
  CPPUNIT_TEST_SUITE_END();

public:
  void test_random_engine_state();
  void test_random_engine_seeding();
  void test_timeout_callback();
};

#ifndef LIBTORRENT_TEST_NET_TEST_THROTTLE_H
#define LIBTORRENT_TEST_NET_TEST_THROTTLE_H

#include "helpers/test_main_thread.h"

class test_throttle : public TestFixtureWithMainThread {
  CPPUNIT_TEST_SUITE(test_throttle);

  CPPUNIT_TEST(test_quota_is_spread_over_the_second);

  CPPUNIT_TEST_SUITE_END();

public:
  void test_quota_is_spread_over_the_second();
};

#endif

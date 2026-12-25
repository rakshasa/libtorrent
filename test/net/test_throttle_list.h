#ifndef LIBTORRENT_TEST_NET_TEST_THROTTLE_LIST_H
#define LIBTORRENT_TEST_NET_TEST_THROTTLE_LIST_H

#include "helpers/test_main_thread.h"

class test_throttle_list : public TestFixtureWithMainThread {
  CPPUNIT_TEST_SUITE(test_throttle_list);

  CPPUNIT_TEST(test_take_disabled);
  CPPUNIT_TEST(test_take_and_return);
  CPPUNIT_TEST(test_take_before_enabled);
  CPPUNIT_TEST(test_take_is_not_the_nodes);
  CPPUNIT_TEST(test_take_shared_by_nodes);

  CPPUNIT_TEST_SUITE_END();

public:
  void test_take_disabled();
  void test_take_and_return();
  void test_take_before_enabled();
  void test_take_is_not_the_nodes();
  void test_take_shared_by_nodes();
};

#endif

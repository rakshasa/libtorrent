#ifndef LIBTORRENT_TEST_NET_TEST_CURL_GET_H
#define LIBTORRENT_TEST_NET_TEST_CURL_GET_H

#include "helpers/test_main_thread.h"

class test_curl_get : public TestFixtureWithMainThread {
  CPPUNIT_TEST_SUITE(test_curl_get);

  CPPUNIT_TEST(test_start_get_after_close);
  CPPUNIT_TEST(test_slots_do_not_retain_stream);
  CPPUNIT_TEST(test_get_starts_at_once);

  CPPUNIT_TEST_SUITE_END();

public:
  void test_start_get_after_close();
  void test_slots_do_not_retain_stream();
  void test_get_starts_at_once();
};

class test_curl_get_range : public TestFixtureWithMainNetTrackerThread {
  CPPUNIT_TEST_SUITE(test_curl_get_range);

  CPPUNIT_TEST(test_receives_range);
  CPPUNIT_TEST(test_receives_one_byte);
  CPPUNIT_TEST(test_refuses_zero_length);
  CPPUNIT_TEST(test_refuses_other_answers);
  CPPUNIT_TEST(test_paused_does_not_time_out);
  CPPUNIT_TEST(test_pauses_again);
  CPPUNIT_TEST(test_closes_while_paused);

  CPPUNIT_TEST_SUITE_END();

public:
  void setUp() override;

  void test_receives_range();
  void test_receives_one_byte();
  void test_refuses_zero_length();
  void test_refuses_other_answers();
  void test_paused_does_not_time_out();
  void test_pauses_again();
  void test_closes_while_paused();
};

#endif

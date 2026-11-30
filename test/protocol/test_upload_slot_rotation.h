#include "test/helpers/test_main_thread.h"

class test_upload_slot_rotation : public TestFixtureWithMainThread {
  CPPUNIT_TEST_SUITE(test_upload_slot_rotation);

  CPPUNIT_TEST(test_cycle_rotates_full_seed);
  CPPUNIT_TEST(test_cycle_keeps_a_peer_that_sends_us_data);
  CPPUNIT_TEST(test_cycle_limited_by_the_queue);
  CPPUNIT_TEST(test_cycle_spares_the_newcomer);
  CPPUNIT_TEST(test_cycle_all_holders_in_grace);
  CPPUNIT_TEST(test_free_slot_is_left_to_the_cycle);
  CPPUNIT_TEST(test_unlimited_is_left_alone);
  CPPUNIT_TEST(test_nothing_waiting);
  CPPUNIT_TEST(test_balance_does_not_rotate);

  CPPUNIT_TEST_SUITE_END();

public:
  void test_cycle_rotates_full_seed();
  void test_cycle_keeps_a_peer_that_sends_us_data();
  void test_cycle_limited_by_the_queue();
  void test_cycle_spares_the_newcomer();
  void test_cycle_all_holders_in_grace();
  void test_free_slot_is_left_to_the_cycle();
  void test_unlimited_is_left_alone();
  void test_nothing_waiting();
  void test_balance_does_not_rotate();
};

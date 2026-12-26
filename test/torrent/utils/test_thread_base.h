#include "helpers/test_fixture.h"

class test_thread_base : public test_fixture {
  CPPUNIT_TEST_SUITE(test_thread_base);

  CPPUNIT_TEST(test_basic);
  CPPUNIT_TEST(test_lifecycle);

  CPPUNIT_TEST(test_interrupt);
  CPPUNIT_TEST(test_interrupt_while_not_polling);
  CPPUNIT_TEST(test_stop);
  CPPUNIT_TEST(test_stop_during_callback);
  CPPUNIT_TEST(test_stop_while_polling);

  CPPUNIT_TEST(test_process_interrupt_callbacks);
  CPPUNIT_TEST(test_process_interrupt_callbacks_outside_thread);
  CPPUNIT_TEST(test_process_interrupt_callbacks_in_callback);
  CPPUNIT_TEST(test_replace_and_cancel_callbacks);
  CPPUNIT_TEST(test_ensure_callback);

  CPPUNIT_TEST_SUITE_END();

public:
  void test_basic();
  void test_lifecycle();

  void test_interrupt();
  void test_interrupt_legacy();
  void test_interrupt_while_not_polling();
  void test_stop();
  void test_stop_during_callback();
  void test_stop_while_polling();

  void test_process_interrupt_callbacks();
  void test_process_interrupt_callbacks_outside_thread();
  void test_process_interrupt_callbacks_in_callback();
  void test_replace_and_cancel_callbacks();
  void test_ensure_callback();
};

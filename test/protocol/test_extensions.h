#include "test/helpers/test_main_thread.h"

class TestExtensions : public TestFixtureWithMainThread {
  CPPUNIT_TEST_SUITE(TestExtensions);

  CPPUNIT_TEST(test_pex_count_released_on_destroy);
  CPPUNIT_TEST(test_pex_count_not_released_twice);
  CPPUNIT_TEST(test_pex_tick_state);
  CPPUNIT_TEST(test_pex_context_ticks);
  CPPUNIT_TEST(test_pending_pex_transitions);
  CPPUNIT_TEST(test_pending_extension_priority);
  CPPUNIT_TEST(test_pending_extension_fallback);
  CPPUNIT_TEST(test_pending_extension_pex_off);

  CPPUNIT_TEST_SUITE_END();

public:
  void test_pex_count_released_on_destroy();
  void test_pex_count_not_released_twice();
  void test_pex_tick_state();
  void test_pex_context_ticks();
  void test_pending_pex_transitions();
  void test_pending_extension_priority();
  void test_pending_extension_fallback();
  void test_pending_extension_pex_off();
};

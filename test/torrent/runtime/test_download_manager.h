#include "helpers/test_main_thread.h"

class test_download_manager : public TestFixtureWithMainThread {
  CPPUNIT_TEST_SUITE(test_download_manager);
  CPPUNIT_TEST(test_main_thread_access);
  CPPUNIT_TEST_SUITE_END();

public:
  void tearDown() override;
  void test_main_thread_access();
};

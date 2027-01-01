#include "test/helpers/test_main_thread.h"

class TestThreadPool : public TestFixtureWithMainThread {
  CPPUNIT_TEST_SUITE(TestThreadPool);

  CPPUNIT_TEST(test_task_is_run_in_other_thread);
  CPPUNIT_TEST(test_idle_thread_is_used_again);
  CPPUNIT_TEST(test_max_thread_count);
  CPPUNIT_TEST(test_workers_need_no_descriptors);
  CPPUNIT_TEST(test_tasks_from_several_threads);
  CPPUNIT_TEST(test_let_go_of_task);
  CPPUNIT_TEST(test_stop_threads);
  CPPUNIT_TEST(test_stop_idle_threads);
  CPPUNIT_TEST(test_many_tasks);

  CPPUNIT_TEST_SUITE_END();

public:
  void setUp() override;

  void test_task_is_run_in_other_thread();
  void test_idle_thread_is_used_again();
  void test_max_thread_count();
  void test_workers_need_no_descriptors();
  void test_tasks_from_several_threads();
  void test_let_go_of_task();
  void test_stop_threads();
  void test_stop_idle_threads();
  void test_many_tasks();
};

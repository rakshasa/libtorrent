#include <functional>

#include "test/helpers/test_main_thread.h"

class TestThreadPool : public TestFixtureWithMainThread {
  CPPUNIT_TEST_SUITE(TestThreadPool);

  CPPUNIT_TEST(test_task_is_received_as_event);
  CPPUNIT_TEST(test_idle_thread_is_used_again);
  CPPUNIT_TEST(test_max_thread_count);
  CPPUNIT_TEST(test_no_descriptors_for_more_threads);
  CPPUNIT_TEST(test_no_descriptors_for_any_thread);
  CPPUNIT_TEST(test_cancel_waiting_task);
  CPPUNIT_TEST(test_cancel_running_task);
  CPPUNIT_TEST(test_cancel_task_finished_at_the_same_time);
  CPPUNIT_TEST(test_add_task_when_one_is_received);
  CPPUNIT_TEST(test_stop_threads);
  CPPUNIT_TEST(test_stop_threads_when_task_is_received);
  CPPUNIT_TEST(test_add_task_twice);
  CPPUNIT_TEST(test_many_tasks);
  CPPUNIT_TEST(test_event_is_woken_and_reported);
  CPPUNIT_TEST(test_task_finishes_beside_reported_event);
  CPPUNIT_TEST(test_events_are_spread_over_the_threads);
  CPPUNIT_TEST(test_event_writes_on_edge);
  CPPUNIT_TEST(test_event_wakes_itself);
  CPPUNIT_TEST(test_remove_event);
  CPPUNIT_TEST(test_remove_reported_event);
  CPPUNIT_TEST(test_remove_event_before_stop_threads);
  CPPUNIT_TEST(test_no_descriptors_for_any_event);

  CPPUNIT_TEST_SUITE_END();

public:
  void setUp() override;

  void test_task_is_received_as_event();
  void test_idle_thread_is_used_again();
  void test_max_thread_count();
  void test_no_descriptors_for_more_threads();
  void test_no_descriptors_for_any_thread();
  void test_cancel_waiting_task();
  void test_cancel_running_task();
  void test_cancel_task_finished_at_the_same_time();
  void test_add_task_when_one_is_received();
  void test_stop_threads();
  void test_stop_threads_when_task_is_received();
  void test_add_task_twice();
  void test_many_tasks();
  void test_event_is_woken_and_reported();
  void test_task_finishes_beside_reported_event();
  void test_events_are_spread_over_the_threads();
  void test_event_writes_on_edge();
  void test_event_wakes_itself();
  void test_remove_event();
  void test_remove_reported_event();
  void test_remove_event_before_stop_threads();
  void test_no_descriptors_for_any_event();

private:
  bool poll_until_true(const std::function<bool()>& test_function);
};

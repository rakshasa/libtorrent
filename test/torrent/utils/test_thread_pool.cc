#include "config.h"

#include "test_thread_pool.h"

#include <atomic>
#include <thread>

#include "test/helpers/test_utils.h"
#include "torrent/exceptions.h"
#include "torrent/runtime/socket_manager.h"
#include "torrent/system/thread_pool.h"

CPPUNIT_TEST_SUITE_NAMED_REGISTRATION(TestThreadPool, "torrent/utils");

namespace {

class TestTask : public torrent::system::PoolTask {
public:
  static std::shared_ptr<TestTask> create() { return std::make_shared<TestTask>(); }

  // The thread that runs the task waits until this is true.
  std::atomic<bool>            can_finish{true};

  std::atomic<bool>            is_running{};
  std::atomic<std::thread::id> run_thread_id;

  int                          received_count{};
  std::function<void()>        slot_received;

protected:
  void run_task() override {
    run_thread_id = std::this_thread::get_id();
    is_running    = true;

    can_finish.wait(false);
  }

  void event_finished() override {
    received_count++;

    if (slot_received)
      slot_received();
  }
};

std::shared_ptr<TestTask>
create_blocked_task() {
  auto task = TestTask::create();
  task->can_finish = false;

  return task;
}

void
unblock_task(const std::shared_ptr<TestTask>& task) {
  task->can_finish = true;
  task->can_finish.notify_all();
}

} // namespace

void
TestThreadPool::setUp() {
  TestFixtureWithMainThread::setUp();

  torrent::runtime::socket_manager()->set_max_size_and_adjust(1024);
}

bool
TestThreadPool::poll_until_true(const std::function<bool()>& test_function) {
  return wait_for_true([&] { m_main_thread->test_poll_events_without_cached_time(); return test_function(); });
}

void
TestThreadPool::test_task_is_received_as_event() {
  torrent::system::ThreadPool pool("test-pool", 4);

  CPPUNIT_ASSERT(pool.thread_count() == 0);

  auto task = TestTask::create();

  CPPUNIT_ASSERT(pool.add_task(task));
  CPPUNIT_ASSERT(pool.thread_count() == 1);
  CPPUNIT_ASSERT(wait_for_true([&] { return pool.idle_thread_count() == 1; }));

  CPPUNIT_ASSERT(task->is_running);
  CPPUNIT_ASSERT(task->run_thread_id.load() != std::this_thread::get_id());

  // Only the poll receives it.
  m_main_thread->test_process_events_without_cached_time();

  CPPUNIT_ASSERT(!task->is_finished());
  CPPUNIT_ASSERT(task->received_count == 0);

  m_main_thread->test_poll_events_without_cached_time();

  CPPUNIT_ASSERT(task->is_finished());
  CPPUNIT_ASSERT(task->received_count == 1);

  m_main_thread->test_poll_events_without_cached_time();

  CPPUNIT_ASSERT(task->received_count == 1);
}

void
TestThreadPool::test_idle_thread_is_used_again() {
  torrent::system::ThreadPool pool("test-pool", 4);

  for (int i = 0; i < 100; i++) {
    auto task = TestTask::create();

    CPPUNIT_ASSERT(pool.add_task(task));
    CPPUNIT_ASSERT(poll_until_true([&] { return task->is_finished(); }));
    CPPUNIT_ASSERT(wait_for_true([&] { return pool.idle_thread_count() == 1; }));
  }

  CPPUNIT_ASSERT(pool.thread_count() == 1);
}

void
TestThreadPool::test_max_thread_count() {
  torrent::system::ThreadPool pool("test-pool", 2);

  std::vector<std::shared_ptr<TestTask>> tasks;

  for (int i = 0; i < 5; i++) {
    tasks.push_back(create_blocked_task());
    CPPUNIT_ASSERT(pool.add_task(tasks.back()));
  }

  CPPUNIT_ASSERT(wait_for_true([&] { return tasks[0]->is_running && tasks[1]->is_running; }));
  CPPUNIT_ASSERT(pool.thread_count() == 2);
  CPPUNIT_ASSERT(pool.idle_thread_count() == 0);
  CPPUNIT_ASSERT(pool.waiting_task_count() == 3);

  for (auto& task : tasks)
    unblock_task(task);

  CPPUNIT_ASSERT(poll_until_true([&] {
      return std::all_of(tasks.begin(), tasks.end(), [](auto& task) { return task->received_count == 1; });
    }));

  CPPUNIT_ASSERT(pool.thread_count() == 2);
  CPPUNIT_ASSERT(pool.waiting_task_count() == 0);
}

void
TestThreadPool::test_workers_need_no_descriptors() {
  auto* socket_manager = torrent::runtime::socket_manager();

  socket_manager->set_category_max_allocation(torrent::runtime::category_internal, 1);
  socket_manager->adjust_allocation();

  torrent::system::ThreadPool pool("test-pool", 4);

  auto task_1 = create_blocked_task();
  auto task_2 = TestTask::create();

  CPPUNIT_ASSERT(pool.add_task(task_1));
  CPPUNIT_ASSERT(pool.add_task(task_2));
  bool second_finished = poll_until_true([&] { return task_2->is_finished(); });

  unblock_task(task_1);

  CPPUNIT_ASSERT(second_finished);
  CPPUNIT_ASSERT(pool.thread_count() == 2);
  CPPUNIT_ASSERT(poll_until_true([&] { return task_1->is_finished(); }));
}

void
TestThreadPool::test_no_descriptors_for_any_thread() {
  auto* socket_manager = torrent::runtime::socket_manager();

  for (uint32_t i = 0; i < 1024; i++)
    socket_manager->add_unmanaged_socket();

  torrent::system::ThreadPool pool("test-pool", 4);

  auto task = TestTask::create();

  CPPUNIT_ASSERT(!pool.add_task(task));
  CPPUNIT_ASSERT(pool.thread_count() == 0);
  CPPUNIT_ASSERT(pool.waiting_task_count() == 0);

  for (uint32_t i = 0; i < 1024; i++)
    socket_manager->remove_unmanaged_socket();

  CPPUNIT_ASSERT(pool.add_task(task));
  CPPUNIT_ASSERT(poll_until_true([&] { return task->is_finished(); }));
}

void
TestThreadPool::test_cancel_waiting_task() {
  torrent::system::ThreadPool pool("test-pool", 1);

  auto task_1 = create_blocked_task();
  auto task_2 = TestTask::create();
  auto task_3 = TestTask::create();

  CPPUNIT_ASSERT(pool.add_task(task_1));
  CPPUNIT_ASSERT(pool.add_task(task_2));
  CPPUNIT_ASSERT(pool.add_task(task_3));

  pool.cancel_task(task_2);
  unblock_task(task_1);

  CPPUNIT_ASSERT(poll_until_true([&] { return task_3->is_finished(); }));
  CPPUNIT_ASSERT(task_1->is_finished());

  CPPUNIT_ASSERT(!task_2->is_running);
  CPPUNIT_ASSERT(!task_2->is_finished());
  CPPUNIT_ASSERT(task_2->received_count == 0);
}

void
TestThreadPool::test_cancel_running_task() {
  torrent::system::ThreadPool pool("test-pool", 1);

  auto task_1 = create_blocked_task();
  auto task_2 = TestTask::create();

  CPPUNIT_ASSERT(pool.add_task(task_1));
  CPPUNIT_ASSERT(wait_for_true([&] { return task_1->is_running.load(); }));

  // Does not wait for the task, this would never return otherwise.
  pool.cancel_task(task_1);
  unblock_task(task_1);

  CPPUNIT_ASSERT(pool.add_task(task_2));
  CPPUNIT_ASSERT(poll_until_true([&] { return task_2->is_finished(); }));

  CPPUNIT_ASSERT(!task_1->is_finished());
  CPPUNIT_ASSERT(task_1->received_count == 0);
}

void
TestThreadPool::test_cancel_task_finished_at_the_same_time() {
  torrent::system::ThreadPool pool("test-pool", 1);

  auto task_1 = TestTask::create();
  auto task_2 = TestTask::create();

  // It may also cancel itself, and drop the last reference its owner has.
  task_1->slot_received = [&] {
      pool.cancel_task(task_2);
      pool.cancel_task(task_1);
      task_1.reset();
    };

  CPPUNIT_ASSERT(pool.add_task(task_1));
  CPPUNIT_ASSERT(pool.add_task(task_2));
  CPPUNIT_ASSERT(wait_for_true([&] { return task_2->is_running && pool.idle_thread_count() == 1; }));

  m_main_thread->test_poll_events_without_cached_time();

  CPPUNIT_ASSERT(task_1 == nullptr);
  CPPUNIT_ASSERT(!task_2->is_finished());
  CPPUNIT_ASSERT(task_2->received_count == 0);
}

void
TestThreadPool::test_add_task_when_one_is_received() {
  torrent::system::ThreadPool pool("test-pool", 1);

  auto task_1 = TestTask::create();
  auto task_2 = TestTask::create();

  task_1->slot_received = [&] { pool.add_task(task_2); };

  CPPUNIT_ASSERT(pool.add_task(task_1));
  CPPUNIT_ASSERT(poll_until_true([&] { return task_2->is_finished(); }));
}

void
TestThreadPool::test_stop_threads() {
  torrent::system::ThreadPool pool("test-pool", 1);

  auto task_1 = create_blocked_task();
  auto task_2 = TestTask::create();

  CPPUNIT_ASSERT(pool.add_task(task_1));
  CPPUNIT_ASSERT(pool.add_task(task_2));
  CPPUNIT_ASSERT(wait_for_true([&] { return task_1->is_running.load(); }));

  auto unblock_thread = std::thread([&]() {
      usleep(20 * 1000);
      unblock_task(task_1);
    });

  pool.stop_threads();

  CPPUNIT_ASSERT(task_1->can_finish);
  CPPUNIT_ASSERT(!task_2->is_running);
  CPPUNIT_ASSERT(pool.thread_count() == 0);

  unblock_thread.join();

  CPPUNIT_ASSERT(!pool.add_task(TestTask::create()));

  // The owner need not know that the threads were stopped.
  pool.cancel_task(task_1);
  pool.cancel_task(task_2);

  m_main_thread->test_poll_events_without_cached_time();

  CPPUNIT_ASSERT(task_1->received_count == 0);
  CPPUNIT_ASSERT(task_2->received_count == 0);
}

void
TestThreadPool::test_stop_threads_when_task_is_received() {
  torrent::system::ThreadPool pool("test-pool", 1);

  auto task_1 = TestTask::create();
  auto task_2 = TestTask::create();

  task_1->slot_received = [&] { pool.stop_threads(); };

  CPPUNIT_ASSERT(pool.add_task(task_1));
  CPPUNIT_ASSERT(pool.add_task(task_2));
  CPPUNIT_ASSERT(wait_for_true([&] { return task_2->is_running && pool.idle_thread_count() == 1; }));

  m_main_thread->test_poll_events_without_cached_time();

  CPPUNIT_ASSERT(task_1->is_finished());
  CPPUNIT_ASSERT(task_2->received_count == 0);
  CPPUNIT_ASSERT(pool.thread_count() == 0);
}

void
TestThreadPool::test_add_task_twice() {
  torrent::system::ThreadPool pool("test-pool", 1);

  auto task = TestTask::create();

  CPPUNIT_ASSERT(pool.add_task(task));
  CPPUNIT_ASSERT_THROW(pool.add_task(task), torrent::internal_error);
  CPPUNIT_ASSERT(poll_until_true([&] { return task->is_finished(); }));
  CPPUNIT_ASSERT_THROW(pool.add_task(task), torrent::internal_error);
}

void
TestThreadPool::test_many_tasks() {
  torrent::system::ThreadPool pool("test-pool", 4);

  std::vector<std::shared_ptr<TestTask>> tasks;

  int received_count{};
  int cancelled_count{};

  for (int i = 0; i < 2000; i++) {
    tasks.push_back(TestTask::create());
    tasks.back()->slot_received = [&] { received_count++; };

    CPPUNIT_ASSERT(pool.add_task(tasks.back()));

    if (i % 3 == 0) {
      pool.cancel_task(tasks[i / 2]);
      m_main_thread->test_poll_events_without_cached_time();
    }
  }

  CPPUNIT_ASSERT(poll_until_true([&] { return pool.waiting_task_count() == 0 && pool.idle_thread_count() == pool.thread_count(); }));
  m_main_thread->test_poll_events_without_cached_time();

  for (auto& task : tasks) {
    CPPUNIT_ASSERT(task->received_count == (task->is_finished() ? 1 : 0));

    if (!task->is_finished())
      cancelled_count++;
  }

  CPPUNIT_ASSERT(received_count + cancelled_count == 2000);
  CPPUNIT_ASSERT(pool.thread_count() <= 4);
}

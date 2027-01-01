#include "config.h"

#include "test_thread_pool.h"

#include <algorithm>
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
  std::atomic<int>             run_count{};

protected:
  void run_task() override {
    run_thread_id = std::this_thread::get_id();
    is_running    = true;

    can_finish.wait(false);
    run_count++;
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

void
TestThreadPool::test_task_is_run_in_other_thread() {
  torrent::system::ThreadPool pool("test-pool", 4);

  CPPUNIT_ASSERT(pool.thread_count() == 0);

  auto task = TestTask::create();

  CPPUNIT_ASSERT(pool.add_task(task));
  CPPUNIT_ASSERT(pool.thread_count() == 1);
  CPPUNIT_ASSERT(wait_for_true([&] { return pool.idle_thread_count() == 1; }));

  CPPUNIT_ASSERT(task->run_count == 1);
  CPPUNIT_ASSERT(task->run_thread_id.load() != std::this_thread::get_id());

  // The pool has let go of it.
  CPPUNIT_ASSERT(task.use_count() == 1);
}

void
TestThreadPool::test_idle_thread_is_used_again() {
  torrent::system::ThreadPool pool("test-pool", 4);

  for (int i = 0; i < 100; i++) {
    auto task = TestTask::create();

    CPPUNIT_ASSERT(pool.add_task(task));
    CPPUNIT_ASSERT(wait_for_true([&] { return task->run_count == 1 && pool.idle_thread_count() == 1; }));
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

  CPPUNIT_ASSERT(wait_for_true([&] { return pool.idle_thread_count() == 2; }));
  CPPUNIT_ASSERT(std::all_of(tasks.begin(), tasks.end(), [](auto& task) { return task->run_count == 1; }));

  CPPUNIT_ASSERT(pool.thread_count() == 2);
  CPPUNIT_ASSERT(pool.waiting_task_count() == 0);
}

void
TestThreadPool::test_workers_need_no_descriptors() {
  auto* socket_manager = torrent::runtime::socket_manager();

  for (uint32_t i = 0; i < 1024; i++)
    socket_manager->add_unmanaged_socket();

  torrent::system::ThreadPool pool("test-pool", 4);

  auto task_1 = create_blocked_task();
  auto task_2 = TestTask::create();

  CPPUNIT_ASSERT(pool.add_task(task_1));
  CPPUNIT_ASSERT(pool.add_task(task_2));
  bool second_finished = wait_for_true([&] { return task_2->run_count == 1; });

  unblock_task(task_1);

  for (uint32_t i = 0; i < 1024; i++)
    socket_manager->remove_unmanaged_socket();

  CPPUNIT_ASSERT(second_finished);
  CPPUNIT_ASSERT(pool.thread_count() == 2);
  CPPUNIT_ASSERT(wait_for_true([&] { return task_1->run_count == 1; }));
}

void
TestThreadPool::test_tasks_from_several_threads() {
  torrent::system::ThreadPool pool("test-pool", 4);

  std::vector<std::shared_ptr<TestTask>> tasks;
  std::vector<std::thread>               threads;
  std::atomic<int>                       added_count{};

  for (int i = 0; i < 400; i++)
    tasks.push_back(TestTask::create());

  for (int i = 0; i < 4; i++) {
    threads.emplace_back([&, i] {
        for (int j = i; j < 400; j += 4)
          added_count += pool.add_task(tasks[j]);
      });
  }

  for (auto& thread : threads)
    thread.join();

  CPPUNIT_ASSERT(added_count == 400);
  CPPUNIT_ASSERT(wait_for_true([&] { return std::all_of(tasks.begin(), tasks.end(), [](auto& task) { return task->run_count == 1; }); }));
  CPPUNIT_ASSERT(pool.thread_count() <= 4);
}

void
TestThreadPool::test_let_go_of_task() {
  torrent::system::ThreadPool pool("test-pool", 1);

  auto task_1 = create_blocked_task();
  auto task_2 = TestTask::create();
  auto task_3 = TestTask::create();

  CPPUNIT_ASSERT(pool.add_task(task_1));
  CPPUNIT_ASSERT(pool.add_task(task_2));
  CPPUNIT_ASSERT(pool.add_task(task_3));
  CPPUNIT_ASSERT(wait_for_true([&] { return task_1->is_running.load(); }));

  // The pool has the first task, but not the others.
  CPPUNIT_ASSERT(task_1.use_count() == 2);
  CPPUNIT_ASSERT(task_2.use_count() == 1);

  task_2.reset();
  unblock_task(task_1);

  CPPUNIT_ASSERT(wait_for_true([&] { return pool.idle_thread_count() == 1; }));
  CPPUNIT_ASSERT(pool.waiting_task_count() == 0);
  CPPUNIT_ASSERT(task_1->run_count == 1);
  CPPUNIT_ASSERT(task_3->run_count == 1);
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

  CPPUNIT_ASSERT(task_1->run_count == 1);
  CPPUNIT_ASSERT(task_2->run_count == 0);
  CPPUNIT_ASSERT(pool.thread_count() == 0);

  unblock_thread.join();

  CPPUNIT_ASSERT(!pool.add_task(TestTask::create()));

  pool.stop_threads();
}

void
TestThreadPool::test_stop_idle_threads() {
  torrent::system::ThreadPool pool("test-pool", 4);

  std::vector<std::shared_ptr<TestTask>> tasks;

  for (int i = 0; i < 4; i++) {
    tasks.push_back(create_blocked_task());
    CPPUNIT_ASSERT(pool.add_task(tasks.back()));
  }

  for (auto& task : tasks)
    unblock_task(task);

  CPPUNIT_ASSERT(wait_for_true([&] { return pool.idle_thread_count() == 4; }));

  pool.stop_threads();

  CPPUNIT_ASSERT(pool.thread_count() == 0);
  CPPUNIT_ASSERT(pool.idle_thread_count() == 0);
}

void
TestThreadPool::test_many_tasks() {
  torrent::system::ThreadPool pool("test-pool", 4);

  std::vector<std::shared_ptr<TestTask>> tasks;

  for (int i = 0; i < 2000; i++) {
    tasks.push_back(TestTask::create());
    CPPUNIT_ASSERT(pool.add_task(tasks.back()));
  }

  CPPUNIT_ASSERT(wait_for_true([&] { return pool.waiting_task_count() == 0 && pool.idle_thread_count() == pool.thread_count(); }));

  CPPUNIT_ASSERT(std::all_of(tasks.begin(), tasks.end(), [](auto& task) { return task->run_count == 1 && task.use_count() == 1; }));

  CPPUNIT_ASSERT(pool.thread_count() <= 4);
}

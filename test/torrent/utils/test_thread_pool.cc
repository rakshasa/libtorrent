#include "config.h"

#include "test_thread_pool.h"

#include <algorithm>
#include <atomic>
#include <fcntl.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>

#include "test/helpers/test_utils.h"
#include "torrent/exceptions.h"
#include "torrent/runtime/socket_manager.h"
#include "torrent/system/poll.h"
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

// Writes zeroes to a socket until it is full, each time it is called.
class TestEvent : public torrent::system::PoolEvent {
public:
  static std::shared_ptr<TestEvent> create() { return std::make_shared<TestEvent>(); }

  TestEvent();
  ~TestEvent() override;

  const char*                  type_name() const override { return "test_event"; }

  size_t                       read_all();

  int                          peer_fd{-1};

  std::atomic<bool>            can_write{true};

  // The number of times the event wakes itself.
  std::atomic<int>             self_wakes{};

  std::atomic<bool>            can_continue{true};
  std::atomic<bool>            is_running{};

  std::atomic<int>             woken_count{};
  std::atomic<int>             write_count{};
  std::atomic<int>             removed_count{};
  std::atomic<size_t>          written_size{};
  std::atomic<std::thread::id> run_thread_id;

  int                          reported_count{};
  std::function<void()>        slot_reported;

  void                         event_read() override {}
  void                         event_write() override;
  void                         event_error() override {}

protected:
  void                         event_woken() override;
  void                         event_removed() override;
  void                         event_reported() override;

private:
  void                         fill_socket();
};

TestEvent::TestEvent() {
  int fds[2];

  CPPUNIT_ASSERT(::socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == 0);
  CPPUNIT_ASSERT(::fcntl(fds[0], F_SETFL, O_NONBLOCK) == 0);
  CPPUNIT_ASSERT(::fcntl(fds[1], F_SETFL, O_NONBLOCK) == 0);

  set_file_descriptor(fds[0]);
  peer_fd = fds[1];
}

TestEvent::~TestEvent() {
  ::close(peer_fd);

  if (!is_open())
    return;

  ::close(file_descriptor());
  reset_file_descriptor();
}

size_t
TestEvent::read_all() {
  char   buffer[4096];
  size_t size{};

  while (true) {
    auto result = ::read(peer_fd, buffer, sizeof(buffer));

    if (result <= 0)
      return size;

    size += result;
  }
}

void
TestEvent::fill_socket() {
  char buffer[4096]{};

  while (can_write) {
    auto result = ::write(file_descriptor(), buffer, sizeof(buffer));

    if (result <= 0)
      return;

    written_size += result;
  }
}

void
TestEvent::event_write() {
  fill_socket();
  write_count++;
}

void
TestEvent::event_woken() {
  run_thread_id = std::this_thread::get_id();
  is_running    = true;

  can_continue.wait(false);

  fill_socket();

  if (!is_polling()) {
    torrent::this_thread::poll()->open(this);
    torrent::this_thread::poll()->insert_write_edge(this);
  }

  woken_count++;

  if (self_wakes > 0) {
    self_wakes--;
    wake();
  }

  report();
}

void
TestEvent::event_removed() {
  if (is_polling())
    torrent::this_thread::poll()->remove_and_close(this);

  ::close(file_descriptor());
  reset_file_descriptor();

  removed_count++;
}

void
TestEvent::event_reported() {
  reported_count++;

  if (slot_reported)
    slot_reported();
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
TestThreadPool::test_no_descriptors_for_more_threads() {
  auto* socket_manager = torrent::runtime::socket_manager();

  socket_manager->set_category_max_allocation(torrent::runtime::category_internal, 1);
  socket_manager->adjust_allocation();

  torrent::system::ThreadPool pool("test-pool", 4);

  auto task_1 = create_blocked_task();
  auto task_2 = TestTask::create();

  CPPUNIT_ASSERT(pool.add_task(task_1));
  CPPUNIT_ASSERT(pool.add_task(task_2));
  CPPUNIT_ASSERT(pool.thread_count() == 1);

  unblock_task(task_1);

  CPPUNIT_ASSERT(poll_until_true([&] { return task_1->is_finished() && task_2->is_finished(); }));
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

  int received_count  = 0;
  int cancelled_count = 0;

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

void
TestThreadPool::test_event_is_woken_and_reported() {
  torrent::system::ThreadPool pool("test-pool", 4);

  auto event = TestEvent::create();

  CPPUNIT_ASSERT(pool.add_event(event));
  CPPUNIT_ASSERT(pool.thread_count() == 1);
  CPPUNIT_ASSERT_THROW(pool.add_event(event), torrent::internal_error);

  CPPUNIT_ASSERT(wait_for_true([&] { return event->woken_count == 1; }));
  CPPUNIT_ASSERT(event->run_thread_id.load() != std::this_thread::get_id());

  // Only the poll receives it.
  m_main_thread->test_process_events_without_cached_time();

  CPPUNIT_ASSERT(event->reported_count == 0);
  CPPUNIT_ASSERT(poll_until_true([&] { return event->reported_count == 1; }));

  auto thread_id = event->run_thread_id.load();

  pool.wake_event(event);

  CPPUNIT_ASSERT(poll_until_true([&] { return event->reported_count == 2; }));
  CPPUNIT_ASSERT(event->woken_count == 2);
  CPPUNIT_ASSERT(event->run_thread_id.load() == thread_id);

  pool.remove_event(event);
}

// A task finishes when another is being received, with an event yet to be.
void
TestThreadPool::test_task_finishes_beside_reported_event() {
  torrent::system::ThreadPool pool("test-pool", 4);

  auto event  = TestEvent::create();
  auto task_1 = TestTask::create();
  auto task_2 = TestTask::create();

  task_1->slot_received = [&] {
      CPPUNIT_ASSERT(pool.add_task(task_2));
      CPPUNIT_ASSERT(wait_for_true([&] { return task_2->is_running && pool.idle_thread_count() == 1; }));
    };

  // Another thread would be started for the task if this one wasn't idle yet.
  CPPUNIT_ASSERT(pool.add_event(event));
  CPPUNIT_ASSERT(wait_for_true([&] { return event->woken_count == 1 && pool.idle_thread_count() == 1; }));

  CPPUNIT_ASSERT(pool.add_task(task_1));
  CPPUNIT_ASSERT(wait_for_true([&] { return pool.idle_thread_count() == 1; }));

  CPPUNIT_ASSERT(poll_until_true([&] { return task_2->is_finished(); }));
  CPPUNIT_ASSERT(event->reported_count == 1);

  pool.remove_event(event);
}

void
TestThreadPool::test_events_are_spread_over_the_threads() {
  torrent::system::ThreadPool pool("test-pool", 2);

  std::vector<std::shared_ptr<TestEvent>> events;

  auto count_on_thread = [&](std::thread::id id) {
      return std::count_if(events.begin(), events.end(), [&](auto& event) { return event->run_thread_id.load() == id; });
    };

  auto add_event = [&] {
      events.push_back(TestEvent::create());

      CPPUNIT_ASSERT(pool.add_event(events.back()));
      CPPUNIT_ASSERT(wait_for_true([&] { return events.back()->woken_count == 1; }));
    };

  for (int i = 0; i < 6; i++)
    add_event();

  CPPUNIT_ASSERT(pool.thread_count() == 2);
  CPPUNIT_ASSERT(count_on_thread(events[0]->run_thread_id) == 3);
  CPPUNIT_ASSERT(count_on_thread(events[1]->run_thread_id) == 3);

  // The place of a removed event is taken by the next one.
  auto thread_id = events[0]->run_thread_id.load();

  pool.remove_event(events[0]);
  events.erase(events.begin());

  add_event();

  CPPUNIT_ASSERT(events.back()->run_thread_id.load() == thread_id);

  for (auto& event : events)
    pool.remove_event(event);
}

void
TestThreadPool::test_event_writes_on_edge() {
  torrent::system::ThreadPool pool("test-pool", 1);

  auto event = TestEvent::create();

  event->can_write = false;

  // There is room in the socket all the time, which is an event only once.
  CPPUNIT_ASSERT(pool.add_event(event));
  CPPUNIT_ASSERT(wait_for_true([&] { return event->write_count == 1; }));

  std::this_thread::sleep_for(50ms);

  CPPUNIT_ASSERT(event->write_count == 1);

  event->can_write = true;
  pool.wake_event(event);

  CPPUNIT_ASSERT(wait_for_true([&] { return event->woken_count == 2; }));

  // Now it was full, so there is an event when it has room again.
  auto written_size = event->written_size.load();

  CPPUNIT_ASSERT(written_size != 0);
  CPPUNIT_ASSERT(event->read_all() >= written_size);
  CPPUNIT_ASSERT(wait_for_true([&] { return event->write_count > 1; }));
  CPPUNIT_ASSERT(event->written_size > written_size);

  pool.remove_event(event);
}

void
TestThreadPool::test_event_wakes_itself() {
  torrent::system::ThreadPool pool("test-pool", 1);

  auto event_1 = TestEvent::create();
  auto event_2 = TestEvent::create();

  event_1->self_wakes = 1 << 30;

  CPPUNIT_ASSERT(pool.add_event(event_1));
  CPPUNIT_ASSERT(pool.add_event(event_2));

  // The other event, and the poll, get their turn.
  CPPUNIT_ASSERT(wait_for_true([&] { return event_2->woken_count == 1; }));

  auto write_count = event_2->write_count.load();

  CPPUNIT_ASSERT(event_2->read_all() != 0);
  CPPUNIT_ASSERT(wait_for_true([&] { return event_2->write_count > write_count; }));
  CPPUNIT_ASSERT(event_1->self_wakes > 0);

  pool.remove_event(event_1);
  pool.remove_event(event_2);

  CPPUNIT_ASSERT(wait_for_true([&] { return event_1->removed_count == 1 && event_2->removed_count == 1; }));
}

void
TestThreadPool::test_remove_event() {
  torrent::system::ThreadPool pool("test-pool", 1);

  auto event_1 = TestEvent::create();
  auto event_2 = TestEvent::create();

  event_1->can_continue = false;

  CPPUNIT_ASSERT(pool.add_event(event_1));
  CPPUNIT_ASSERT(wait_for_true([&] { return event_1->is_running.load(); }));

  // Removed before its thread has seen it.
  CPPUNIT_ASSERT(pool.add_event(event_2));

  pool.remove_event(event_2);
  pool.wake_event(event_2);

  CPPUNIT_ASSERT_THROW(pool.remove_event(event_2), torrent::internal_error);

  event_1->can_continue = true;
  event_1->can_continue.notify_all();

  CPPUNIT_ASSERT(wait_for_true([&] { return event_2->removed_count == 1; }));
  CPPUNIT_ASSERT(event_2->woken_count == 0);

  pool.remove_event(event_1);

  CPPUNIT_ASSERT(wait_for_true([&] { return event_1->removed_count == 1; }));
  CPPUNIT_ASSERT(event_1->woken_count == 1);

  // The report was made before it was removed.
  m_main_thread->test_poll_events_without_cached_time();

  CPPUNIT_ASSERT(event_1->reported_count == 0);
}

void
TestThreadPool::test_remove_reported_event() {
  torrent::system::ThreadPool pool("test-pool", 2);

  auto event_1 = TestEvent::create();
  auto event_2 = TestEvent::create();

  // Whichever is received first removes the other.
  event_1->slot_reported = [&] { pool.remove_event(event_2); };
  event_2->slot_reported = [&] { pool.remove_event(event_1); };

  CPPUNIT_ASSERT(pool.add_event(event_1));
  CPPUNIT_ASSERT(pool.add_event(event_2));
  CPPUNIT_ASSERT(wait_for_true([&] { return event_1->woken_count == 1 && event_2->woken_count == 1 && pool.idle_thread_count() == 2; }));

  m_main_thread->test_poll_events_without_cached_time();

  CPPUNIT_ASSERT(event_1->reported_count + event_2->reported_count == 1);

  pool.remove_event(event_1->reported_count == 1 ? event_1 : event_2);
}

void
TestThreadPool::test_remove_event_before_stop_threads() {
  torrent::system::ThreadPool pool("test-pool", 2);

  std::vector<std::shared_ptr<TestEvent>> events;

  for (int i = 0; i < 100; i++) {
    events.push_back(TestEvent::create());
    CPPUNIT_ASSERT(pool.add_event(events.back()));
  }

  for (auto& event : events)
    pool.remove_event(event);

  pool.stop_threads();

  for (auto& event : events) {
    CPPUNIT_ASSERT(event->removed_count == 1);
    CPPUNIT_ASSERT(!event->is_open());
  }

  auto event = TestEvent::create();

  CPPUNIT_ASSERT(!pool.add_event(event));
}

void
TestThreadPool::test_no_descriptors_for_any_event() {
  auto* socket_manager = torrent::runtime::socket_manager();

  for (uint32_t i = 0; i < 1024; i++)
    socket_manager->add_unmanaged_socket();

  torrent::system::ThreadPool pool("test-pool", 4);

  auto event = TestEvent::create();

  CPPUNIT_ASSERT(!pool.add_event(event));
  CPPUNIT_ASSERT(pool.thread_count() == 0);

  for (uint32_t i = 0; i < 1024; i++)
    socket_manager->remove_unmanaged_socket();

  CPPUNIT_ASSERT(pool.add_event(event));
  CPPUNIT_ASSERT(wait_for_true([&] { return event->woken_count == 1; }));

  pool.remove_event(event);
}

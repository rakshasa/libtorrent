#include "config.h"

#include "torrent/system/thread_pool.h"

#include <algorithm>

#include "net/event_fd.h"
#include "torrent/exceptions.h"
#include "torrent/runtime/socket_manager.h"
#include "torrent/system/thread.h"

namespace torrent::system {

class ThreadPoolEvent : public net::EventFd {
public:
  ThreadPoolEvent(ThreadPool* pool) : m_pool(pool) {}

  const char*         type_name() const override { return "thread_pool"; }

protected:
  void                event_read() override;

private:
  ThreadPool*         m_pool;
};

class ThreadPoolThread : public Thread {
public:
  ThreadPoolThread(ThreadPool* pool, const char* name) : m_pool(pool), m_name(name) {}

  const char*         name() const override { return m_name; }

  void                init_thread() override { m_state = STATE_INITIALIZED; }

  // Only used by the thread the pool belongs to.
  size_t              event_count() const    { return m_event_count; }
  void                increment_events()     { m_event_count++; }
  void                decrement_events()     { m_event_count--; }

  void                wake_event(ThreadPool::event_ptr event, bool is_removed = false);

protected:
  void                      call_events() override;
  std::chrono::microseconds next_timeout() override { return 10min; }

private:
  void                process_woken_events();

  ThreadPool*         m_pool;
  const char*         m_name;

  size_t              m_event_count{};

  align_cacheline

  std::mutex                         m_events_mutex;

  // Guarded by m_events_mutex.
  std::vector<ThreadPool::event_ptr> m_woken_events;
};

// The signal is cleared first, a task that finishes after this sends a new one.
void
ThreadPoolEvent::event_read() {
  EventFd::event_read();
  m_pool->receive_finished_tasks();
  m_pool->receive_reported_events();
}

void
ThreadPoolThread::wake_event(ThreadPool::event_ptr event, bool is_removed) {
  bool should_interrupt{};

  {
    auto lock = std::scoped_lock(m_events_mutex);

    if (event->m_is_removed)
      return;

    if (is_removed)
      event->m_is_removed = true;

    if (event->m_is_woken)
      return;

    event->m_is_woken = true;
    should_interrupt  = m_woken_events.empty();

    m_woken_events.push_back(std::move(event));
  }

  if (should_interrupt)
    interrupt();
}

// An event woken during this is left for the next time, so that the poll is not kept waiting.
void
ThreadPoolThread::process_woken_events() {
  std::vector<ThreadPool::event_ptr> woken_events;

  {
    auto lock = std::scoped_lock(m_events_mutex);

    woken_events.swap(m_woken_events);
  }

  for (auto& event : woken_events) {
    bool is_removed{};

    {
      auto lock = std::scoped_lock(m_events_mutex);

      event->m_is_woken = false;
      is_removed        = event->m_is_removed;
    }

    if (is_removed)
      event->event_removed();
    else
      event->event_woken();
  }
}

void
ThreadPoolThread::call_events() {
  if (has_do_shutdown()) {
    if (has_did_shutdown())
      throw internal_error("Already triggered shutdown.");

    // The events that were removed before this still have to leave the poll.
    process_woken_events();

    m_flags |= flag_did_shutdown;
    throw shutdown_exception();
  }

  process_callbacks();
  process_woken_events();

  while (auto task = m_pool->next_task(this)) {
    task->run_task();
    m_pool->finish_task(std::move(task));
  }
}

PoolTask::~PoolTask() = default;
PoolEvent::~PoolEvent() = default;

void
PoolEvent::wake() {
  m_thread->wake_event(shared_from_this());
}

void
PoolEvent::report() {
  m_pool->report_event(shared_from_this());
}

ThreadPool::ThreadPool(const char* thread_name, size_t max_thread_count)
  : m_thread_name(thread_name),
    m_max_thread_count(max_thread_count) {
}

ThreadPool::~ThreadPool() {
  stop_threads();
}

size_t
ThreadPool::idle_thread_count() {
  auto lock = std::scoped_lock(m_mutex);

  return m_idle_threads.size();
}

size_t
ThreadPool::waiting_task_count() {
  auto lock = std::scoped_lock(m_mutex);

  return m_waiting_tasks.size();
}

bool
ThreadPool::add_task(const task_ptr& task) {
  if (task->m_state != PoolTask::STATE_NEW)
    throw internal_error("ThreadPool::add_task() called with a task that has been added before.");

  verify_owner();

  if (m_is_stopped)
    return false;

  ThreadPoolThread* idle_thread{};

  {
    auto lock = std::scoped_lock(m_mutex);

    m_waiting_tasks.push_back(task);

    if (!m_idle_threads.empty()) {
      idle_thread = m_idle_threads.back();
      m_idle_threads.pop_back();
    }
  }

  if (idle_thread != nullptr)
    idle_thread->interrupt();
  else if (m_threads.size() < m_max_thread_count)
    start_thread();

  if (m_threads.empty()) {
    m_waiting_tasks.clear();
    return false;
  }

  task->m_state = PoolTask::STATE_ADDED;
  return true;
}

void
ThreadPool::cancel_task(const task_ptr& task) {
  if (task->m_state != PoolTask::STATE_ADDED)
    return;

  task->m_state = PoolTask::STATE_CANCELLED;

  auto lock = std::scoped_lock(m_mutex);
  auto itr  = std::find(m_waiting_tasks.begin(), m_waiting_tasks.end(), task);

  if (itr != m_waiting_tasks.end())
    m_waiting_tasks.erase(itr);
}

bool
ThreadPool::add_event(const event_ptr& event) {
  if (event->m_thread != nullptr)
    throw internal_error("ThreadPool::add_event() called with an event that has been added before.");

  verify_owner();

  if (m_is_stopped)
    return false;

  auto* thread = thread_with_fewest_events();

  if (m_threads.size() < m_max_thread_count && (thread == nullptr || thread->event_count() != 0)) {
    start_thread();
    thread = thread_with_fewest_events();
  }

  if (thread == nullptr)
    return false;

  thread->increment_events();

  event->m_pool   = this;
  event->m_thread = thread;

  thread->wake_event(event);
  return true;
}

void
ThreadPool::wake_event(const event_ptr& event) {
  if (m_is_stopped)
    return;

  event->m_thread->wake_event(event);
}

void
ThreadPool::remove_event(const event_ptr& event) {
  if (m_is_stopped)
    throw internal_error("ThreadPool::remove_event() called after the threads were stopped.");

  if (event->m_is_removed)
    throw internal_error("ThreadPool::remove_event() called with an event that has been removed before.");

  event->m_thread->decrement_events();
  event->m_thread->wake_event(event, true);
}

void
ThreadPool::stop_threads() {
  if (m_is_stopped)
    return;

  m_is_stopped = true;

  {
    auto lock = std::scoped_lock(m_mutex);

    m_waiting_tasks.clear();
  }

  for (auto& thread : m_threads)
    thread->stop_thread_wait();

  m_idle_threads.clear();
  m_threads.clear();
  m_finished_tasks.clear();
  m_reported_events.clear();

  if (m_event != nullptr)
    m_event->remove_from_poll(this_thread::poll());
}

void
ThreadPool::verify_owner() {
  if (m_owner == nullptr)
    m_owner = this_thread::thread();

  if (m_owner != this_thread::thread())
    throw internal_error("ThreadPool::verify_owner() called from a thread the pool does not belong to.");
}

void
ThreadPool::start_thread() {
  if (!runtime::socket_manager()->can_open_socket(runtime::category_internal))
    return;

  try {
    if (m_event == nullptr) {
      auto event = std::make_unique<ThreadPoolEvent>(this);

      event->add_to_poll();
      m_event = std::move(event);
    }

    auto thread = std::make_unique<ThreadPoolThread>(this, m_thread_name);

    thread->init_thread();
    thread->start_thread();

    m_threads.push_back(std::move(thread));

  } catch (const internal_error&) {
    // The threads that are already running, if any, do the work.
  }
}

ThreadPoolThread*
ThreadPool::thread_with_fewest_events() {
  auto itr = std::min_element(m_threads.begin(), m_threads.end(), [](auto& a, auto& b) {
      return a->event_count() < b->event_count();
    });

  if (itr == m_threads.end())
    return nullptr;

  return itr->get();
}

ThreadPool::task_ptr
ThreadPool::next_task(ThreadPoolThread* thread) {
  auto lock = std::scoped_lock(m_mutex);
  auto itr  = std::find(m_idle_threads.begin(), m_idle_threads.end(), thread);

  if (m_waiting_tasks.empty()) {
    if (itr == m_idle_threads.end())
      m_idle_threads.push_back(thread);

    return nullptr;
  }

  // Woken by something else than add_task().
  if (itr != m_idle_threads.end())
    m_idle_threads.erase(itr);

  auto task = std::move(m_waiting_tasks.front());
  m_waiting_tasks.pop_front();

  return task;
}

void
ThreadPool::finish_task(task_ptr task) {
  bool should_signal{};

  {
    auto lock = std::scoped_lock(m_mutex);

    should_signal = m_finished_tasks.empty();
    m_finished_tasks.push_back(std::move(task));
  }

  if (should_signal)
    m_event->send_signal();
}

void
ThreadPool::report_event(event_ptr event) {
  bool should_signal{};

  {
    auto lock = std::scoped_lock(m_mutex);

    if (event->m_is_reported)
      return;

    event->m_is_reported = true;
    should_signal        = m_reported_events.empty();

    m_reported_events.push_back(std::move(event));
  }

  if (should_signal)
    m_event->send_signal();
}

// Any of the tasks may be cancelled, or the threads stopped, by the ones received before it.
void
ThreadPool::receive_finished_tasks() {
  std::vector<task_ptr> finished_tasks;

  {
    auto lock = std::scoped_lock(m_mutex);

    finished_tasks.swap(m_finished_tasks);
  }

  for (auto& task : finished_tasks) {
    if (m_is_stopped)
      return;

    if (task->m_state != PoolTask::STATE_ADDED)
      continue;

    task->m_state = PoolTask::STATE_FINISHED;
    task->event_finished();
  }
}

// The events are marked as received first, a report made after this is received the next time.
void
ThreadPool::receive_reported_events() {
  std::vector<event_ptr> reported_events;

  if (m_is_stopped)
    return;

  {
    auto lock = std::scoped_lock(m_mutex);

    reported_events.swap(m_reported_events);

    for (auto& event : reported_events)
      event->m_is_reported = false;
  }

  for (auto& event : reported_events) {
    if (m_is_stopped)
      return;

    if (!event->m_is_removed)
      event->event_reported();
  }
}

} // namespace torrent::system

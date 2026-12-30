#include "config.h"

#include "torrent/system/thread_pool.h"

#include <algorithm>
#include <pthread.h>
#include <system_error>

#include "torrent/exceptions.h"
#include "torrent/system/callbacks.h"
#include "torrent/system/thread.h"

namespace torrent::system {

PoolTask::~PoolTask() = default;

ThreadPool::ThreadPool(const char* thread_name, size_t max_thread_count)
  : m_thread_name(thread_name),
    m_max_thread_count(max_thread_count),
    m_callback_finished(make_callback_id()) {
}

ThreadPool::~ThreadPool() {
  stop_threads();
}

size_t
ThreadPool::idle_thread_count() {
  auto lock = std::scoped_lock(m_mutex);

  return m_idle_thread_count;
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

  if (m_owner == nullptr)
    m_owner = Thread::self();

  if (m_owner == nullptr || m_owner != Thread::self())
    throw internal_error("ThreadPool::add_task() called from a thread the pool does not belong to.");

  auto lock = std::unique_lock(m_mutex);

  if (m_is_stopped)
    return false;

  // Count a thread we have woken against the task still waiting for it.
  bool wake_thread = m_idle_thread_count > m_waiting_tasks.size();

  if (!wake_thread && m_threads.size() < m_max_thread_count)
    start_thread();

  if (m_threads.empty())
    return false;

  m_waiting_tasks.push_back(task);
  task->m_state = PoolTask::STATE_ADDED;

  if (wake_thread) {
    m_wakeup.store(true, std::memory_order_release);
    lock.unlock();
    m_wakeup.notify_one();
  }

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

void
ThreadPool::stop_threads() {
  {
    auto lock = std::scoped_lock(m_mutex);

    if (m_is_stopped)
      return;

    m_is_stopped = true;
    m_waiting_tasks.clear();
  }

  m_wakeup.store(true, std::memory_order_release);
  m_wakeup.notify_all();

  for (auto& thread : m_threads)
    thread.join();

  m_threads.clear();
  m_finished_tasks.clear();

  if (m_owner != nullptr)
    m_owner->cancel_callback(m_callback_finished);
}

void
ThreadPool::start_thread() {
  try {
    m_threads.emplace_back(&ThreadPool::run_tasks, this);

  } catch (const std::system_error&) {
    // The threads that are already running, if any, do the work.
  }
}

void
ThreadPool::run_tasks() {
#if defined(HAS_PTHREAD_SETNAME_NP_DARWIN)
  pthread_setname_np(m_thread_name);
#elif defined(HAS_PTHREAD_SETNAME_NP_GENERIC)
  pthread_setname_np(pthread_self(), m_thread_name);
#endif

  while (auto task = next_task()) {
    task->run_task();
    finish_task(std::move(task));
  }
}

ThreadPool::task_ptr
ThreadPool::next_task() {
  auto lock = std::unique_lock(m_mutex);

  while (m_waiting_tasks.empty() && !m_is_stopped) {
    // Clear the wakeup only under the lock, while there is no work for any thread.
    m_wakeup.store(false, std::memory_order_relaxed);
    m_idle_thread_count++;
    lock.unlock();

    m_wakeup.wait(false, std::memory_order_acquire);

    lock.lock();
    m_idle_thread_count--;
  }

  if (m_is_stopped)
    return nullptr;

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
    m_owner->callback(m_callback_finished, [this] { receive_finished_tasks(); });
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

} // namespace torrent::system

#include "config.h"

#include "torrent/system/thread_pool.h"

#include <pthread.h>
#include <system_error>

#include "torrent/exceptions.h"

namespace torrent::system {

PoolTask::~PoolTask() = default;

ThreadPool::ThreadPool(const char* thread_name, size_t max_thread_count)
  : m_thread_name(thread_name),
    m_max_thread_count(max_thread_count),
    m_owner_id(std::this_thread::get_id()) {
}

ThreadPool::~ThreadPool() {
  stop_threads();
}

size_t
ThreadPool::idle_thread_count() {
  auto guard = std::scoped_lock(m_mutex);

  return m_idle_thread_count;
}

size_t
ThreadPool::waiting_task_count() {
  auto guard = std::scoped_lock(m_mutex);

  return m_waiting_tasks.size();
}

ThreadPool::position_type
ThreadPool::add_task(task_ptr task) {
  if (std::this_thread::get_id() != m_owner_id)
    throw internal_error("ThreadPool::add_task() called from a thread the pool does not belong to.");

  auto guard = std::scoped_lock(m_mutex);

  if (m_is_stopped)
    return 0;

  // Each task already waiting takes one of the idle threads.
  if (m_waiting_tasks.size() >= m_idle_thread_count && m_threads.size() < m_max_thread_count)
    start_thread();

  if (m_threads.empty())
    return 0;

  m_waiting_tasks.push_back(std::move(task));
  m_cond_wakeup.notify_one();

  return m_first_position + m_waiting_tasks.size() - 1;
}

void
ThreadPool::cancel_task(position_type position) {
  auto guard = std::scoped_lock(m_mutex);

  // A thread has already taken the task.
  if (position < m_first_position)
    return;

  if (position - m_first_position >= m_waiting_tasks.size())
    throw internal_error("ThreadPool::cancel_task() called with a position that is not in the queue.");

  m_waiting_tasks[position - m_first_position].reset();
}

void
ThreadPool::stop_threads() {
  {
    auto guard = std::scoped_lock(m_mutex);

    m_is_stopped = true;
  }

  m_cond_wakeup.notify_all();

  for (auto& thread : m_threads)
    thread.join();

  m_threads.clear();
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

  while (auto task = next_task())
    task->run_task();
}

ThreadPool::task_ptr
ThreadPool::next_task() {
  auto guard = std::unique_lock(m_mutex);

  while (true) {
    if (m_is_stopped)
      return nullptr;

    if (m_waiting_tasks.empty()) {
      m_idle_thread_count++;
      m_cond_wakeup.wait(guard);
      m_idle_thread_count--;
      continue;
    }

    auto task = std::move(m_waiting_tasks.front());

    m_waiting_tasks.pop_front();
    m_first_position++;

    if (task != nullptr)
      return task;
  }
}

} // namespace torrent::system

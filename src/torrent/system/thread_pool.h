#ifndef LIBTORRENT_TORRENT_SYSTEM_THREAD_POOL_H
#define LIBTORRENT_TORRENT_SYSTEM_THREAD_POOL_H

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>
#include <torrent/system/common.h>

namespace torrent::system {

class LIBTORRENT_EXPORT PoolTask {
public:
  PoolTask() = default;
  virtual ~PoolTask();

protected:
  friend class ThreadPool;

  // Called in a thread of the pool, which may also be the one to delete the task.
  //
  // The pool does nothing when the task is done. If a thread waits for the result, the task passes it
  // on by itself, with a callback for example.
  virtual void        run_task() = 0;

private:
  PoolTask(const PoolTask&) = delete;
  PoolTask& operator=(const PoolTask&) = delete;
};

// Runs tasks in the order they are added, each in one of up to max_thread_count threads. A thread is
// only started when no other is idle.
//
// The thread that creates the pool owns it. Only the owner adds tasks and stops the threads.
class LIBTORRENT_EXPORT ThreadPool {
public:
  using task_ptr      = std::shared_ptr<PoolTask>;
  using position_type = uint64_t;

  ThreadPool(const char* thread_name, size_t max_thread_count);
  ~ThreadPool();

  size_t              thread_count() const;
  size_t              idle_thread_count();

  // Includes cancelled tasks that no thread has skipped yet.
  size_t              waiting_task_count();

  // Returns the position of the task in the queue, counted from the first task ever added. Returns
  // zero if there is no thread to run the task, nor any way to start one.
  position_type       add_task(task_ptr task);

  // Does not wait. The task is left to finish if a thread has already taken it.
  void                cancel_task(position_type position);

  // Waits for the tasks that are running. The rest are never run, and none can be added after this.
  void                stop_threads();

private:
  ThreadPool(const ThreadPool&) = delete;
  ThreadPool& operator=(const ThreadPool&) = delete;

  void                start_thread();

  void                run_tasks();
  task_ptr            next_task();

  const char*              m_thread_name;
  size_t                   m_max_thread_count;
  std::thread::id          m_owner_id;
  std::vector<std::thread> m_threads;

  align_cacheline

  std::mutex               m_mutex;
  std::condition_variable  m_cond_wakeup;

  // Guarded by m_mutex.
  bool                     m_is_stopped{};
  size_t                   m_idle_thread_count{};

  // Cancelled tasks are null.
  std::deque<task_ptr>     m_waiting_tasks;
  position_type            m_first_position{1};
};

inline size_t ThreadPool::thread_count() const { return m_threads.size(); }

} // namespace torrent::system

#endif

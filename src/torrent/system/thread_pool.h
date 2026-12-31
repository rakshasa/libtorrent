#ifndef LIBTORRENT_TORRENT_SYSTEM_THREAD_POOL_H
#define LIBTORRENT_TORRENT_SYSTEM_THREAD_POOL_H

#include <atomic>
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

// Named workers wait on a shared atomic. The thread that creates the pool owns it.
class LIBTORRENT_EXPORT ThreadPool {
public:
  using task_ptr = std::shared_ptr<PoolTask>;

  ThreadPool(const char* thread_name, size_t max_thread_count);
  ~ThreadPool();

  size_t              thread_count() const;
  size_t              idle_thread_count();
  size_t              waiting_task_count();

  // Only the owner adds tasks. Returns false if there is no thread to run the task, nor any way to start one.
  bool                add_task(const task_ptr& task);

  // Does not wait. The task is left to finish if a thread has already taken it.
  void                cancel_task(const task_ptr& task);

  // Waits for the tasks that are running, and drops the rest. None can be added after this.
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

  std::atomic<int>         m_wakeup{};
  std::mutex               m_mutex;

  // Guarded by m_mutex.
  bool                     m_is_stopped{};
  size_t                   m_idle_thread_count{};
  std::deque<task_ptr>     m_waiting_tasks;
};

inline size_t ThreadPool::thread_count() const { return m_threads.size(); }

} // namespace torrent::system

#endif

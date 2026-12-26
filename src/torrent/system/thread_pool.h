// Runs tasks on threads of its own, for work that would keep the calling thread waiting.
//
// A task goes to an idle thread. If there is none a new one is started, up to the maximum. Each has
// its own Poll, which is where it waits while it is idle.
//
// The pool belongs to the thread that adds the first task. All the public member functions are to be
// called from that thread, and the finished tasks are received there as a read event in its Poll.

#ifndef LIBTORRENT_TORRENT_SYSTEM_THREAD_POOL_H
#define LIBTORRENT_TORRENT_SYSTEM_THREAD_POOL_H

#include <deque>
#include <memory>
#include <mutex>
#include <vector>
#include <torrent/system/common.h>

namespace torrent::system {

class ThreadPoolEvent;
class ThreadPoolThread;

class LIBTORRENT_EXPORT PoolTask {
public:
  PoolTask() = default;
  virtual ~PoolTask();

  bool                is_finished() const;

protected:
  friend class ThreadPool;
  friend class ThreadPoolThread;

  // Called in a thread of the pool. The task may be cancelled at any time, so use only what it keeps
  // to itself.
  virtual void        run_task() = 0;

  // Called in the thread the pool belongs to, unless the task was cancelled.
  virtual void        event_finished() = 0;

private:
  PoolTask(const PoolTask&) = delete;
  PoolTask& operator=(const PoolTask&) = delete;

  enum state_type {
    STATE_NEW,
    STATE_ADDED,
    STATE_FINISHED,
    STATE_CANCELLED
  };

  // Not used by the threads of the pool.
  state_type          m_state{STATE_NEW};
};

class LIBTORRENT_EXPORT ThreadPool {
public:
  using task_ptr = std::shared_ptr<PoolTask>;

  ThreadPool(const char* thread_name, size_t max_thread_count);
  ~ThreadPool();

  size_t              thread_count() const;
  size_t              idle_thread_count();
  size_t              waiting_task_count();

  // Returns false if there is no thread to run the task, nor any way to start one.
  bool                add_task(const task_ptr& task);

  // Does not wait. The task is left to finish if it is already running.
  void                cancel_task(const task_ptr& task);

  // Waits for the tasks that are running, and drops the rest. No task is received after this, and
  // none can be added.
  void                stop_threads();

private:
  ThreadPool(const ThreadPool&) = delete;
  ThreadPool& operator=(const ThreadPool&) = delete;

  friend class ThreadPoolEvent;
  friend class ThreadPoolThread;

  void                start_thread();

  // Called by the threads of the pool. A thread that gets no task is idle.
  task_ptr            next_task(ThreadPoolThread* thread);
  void                finish_task(task_ptr task);

  void                receive_finished_tasks();

  const char*                                    m_thread_name;
  size_t                                         m_max_thread_count;

  Thread*                                        m_owner{};
  bool                                           m_is_stopped{};

  std::unique_ptr<ThreadPoolEvent>               m_event;
  std::vector<std::unique_ptr<ThreadPoolThread>> m_threads;

  align_cacheline

  std::mutex                                     m_mutex;

  // Guarded by m_mutex.
  std::deque<task_ptr>                           m_waiting_tasks;
  std::vector<task_ptr>                          m_finished_tasks;
  std::vector<ThreadPoolThread*>                 m_idle_threads;
};

inline bool   PoolTask::is_finished() const    { return m_state == STATE_FINISHED; }

inline size_t ThreadPool::thread_count() const { return m_threads.size(); }

} // namespace torrent::system

#endif

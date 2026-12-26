// Runs tasks on threads of its own, for work that would keep the calling thread waiting.
//
// A task goes to an idle thread. If there is none a new one is started, up to the maximum. Each has
// its own Poll, which is where it waits while it is idle.
//
// An event is given to the thread that has the fewest of them and stays there until it is removed.
// Threads that have events shouldn't be given tasks that wait, so use a pool for each.
//
// The pool belongs to the thread that adds the first task or event. All the public member functions
// are to be called from that thread, and the finished tasks and the reports of the events are
// received there as a read event in its Poll.

#ifndef LIBTORRENT_TORRENT_SYSTEM_THREAD_POOL_H
#define LIBTORRENT_TORRENT_SYSTEM_THREAD_POOL_H

#include <deque>
#include <memory>
#include <mutex>
#include <vector>
#include <torrent/system/common.h>
#include <torrent/system/event.h>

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

// An event that is polled by a thread of the pool, which is the one that calls event_read(),
// event_write() and event_error().
class LIBTORRENT_EXPORT PoolEvent : public Event, public std::enable_shared_from_this<PoolEvent> {
public:
  ~PoolEvent() override;

protected:
  friend class ThreadPool;
  friend class ThreadPoolThread;

  // Called in a thread of the pool after the event has been added, and each time it is woken. Several
  // wakes may become one call. Open the event in this_thread::poll() the first time.
  virtual void        event_woken() = 0;

  // The last call in the thread of the pool, where the event is to leave the poll. It might not have
  // been woken before this.
  virtual void        event_removed() = 0;

  // Called in the thread the pool belongs to after report(), unless the event was removed. Several
  // reports may become one call.
  virtual void        event_reported() = 0;

  // May be called by any thread until the threads of the pool are stopped. An event that wakes itself
  // lets the others go first.
  void                wake();

  // Called by the thread of the pool.
  void                report();

private:
  ThreadPool*         m_pool{};
  ThreadPoolThread*   m_thread{};

  // Guarded by the mutex of the thread. Only the owner of the pool sets m_is_removed, so it may read
  // it without the mutex.
  bool                m_is_woken{};
  bool                m_is_removed{};

  // Guarded by the mutex of the pool.
  bool                m_is_reported{};
};

class LIBTORRENT_EXPORT ThreadPool {
public:
  using task_ptr  = std::shared_ptr<PoolTask>;
  using event_ptr = std::shared_ptr<PoolEvent>;

  ThreadPool(const char* thread_name, size_t max_thread_count);
  ~ThreadPool();

  size_t              thread_count() const;
  size_t              idle_thread_count();
  size_t              waiting_task_count();

  // Returns false if there is no thread to run the task, nor any way to start one.
  bool                add_task(const task_ptr& task);

  // Does not wait. The task is left to finish if it is already running.
  void                cancel_task(const task_ptr& task);

  // Returns false if there is no thread for the event, nor any way to start one.
  bool                add_event(const event_ptr& event);

  // Does not wait. All events have to be removed before the threads are stopped.
  void                wake_event(const event_ptr& event);
  void                remove_event(const event_ptr& event);

  // Waits for the tasks that are running and for the events that were removed, and drops the rest of
  // the tasks. Nothing is received after this, and nothing can be added.
  void                stop_threads();

private:
  ThreadPool(const ThreadPool&) = delete;
  ThreadPool& operator=(const ThreadPool&) = delete;

  friend class PoolEvent;
  friend class ThreadPoolEvent;
  friend class ThreadPoolThread;

  void                verify_owner();

  void                start_thread();
  ThreadPoolThread*   thread_with_fewest_events();

  // Called by the threads of the pool. A thread that gets no task is idle.
  task_ptr            next_task(ThreadPoolThread* thread);
  void                finish_task(task_ptr task);
  void                report_event(event_ptr event);

  void                receive_finished_tasks();
  void                receive_reported_events();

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
  std::vector<event_ptr>                         m_reported_events;
  std::vector<ThreadPoolThread*>                 m_idle_threads;
};

inline bool   PoolTask::is_finished() const    { return m_state == STATE_FINISHED; }

inline size_t ThreadPool::thread_count() const { return m_threads.size(); }

} // namespace torrent::system

#endif

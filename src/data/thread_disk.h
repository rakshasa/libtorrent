#ifndef LIBTORRENT_DATA_THREAD_DISK_H
#define LIBTORRENT_DATA_THREAD_DISK_H

#include <memory>

#include "torrent/common.h"
#include "torrent/system/thread.h"

namespace torrent {

class HashCheckQueue;

class LIBTORRENT_EXPORT ThreadDisk : public system::Thread {
public:
  // Enough for a hard disk to order the reads of several peers, few enough to cost little.
  static constexpr size_t max_chunk_read_threads = 8;

  ~ThreadDisk() override;

  static void        create_thread();
  static void        destroy_thread();
  static ThreadDisk* thread_disk();

  const char*        name() const override { return "rtorrent-disk"; }

  void               init_thread() override;
  void               cleanup_thread() override;

  HashCheckQueue*    hash_check_queue()    { return m_hash_check_queue.get(); }

  // For reading blocks that peers wait for, a hash check of a large chunk would delay them in this
  // thread. The pool belongs to the main thread.
  system::ThreadPool* chunk_read_pool();

private:
  ThreadDisk() = default;

  void                      call_events() override;
  std::chrono::microseconds next_timeout() override;

  static ThreadDisk*                  m_thread_disk;

  std::unique_ptr<HashCheckQueue>     m_hash_check_queue;
  std::unique_ptr<system::ThreadPool> m_chunk_read_pool;
};

inline system::ThreadPool* ThreadDisk::chunk_read_pool() { return m_chunk_read_pool.get(); }

} // namespace torrent

#endif // LIBTORRENT_DATA_THREAD_DISK_H

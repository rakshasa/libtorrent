#include "config.h"

#include "data/thread_disk.h"

#include <cassert>

#include "thread_main.h"
#include "data/chunk_write_queue.h"
#include "data/hash_check_queue.h"
#include "data/hash_queue.h"
#include "torrent/exceptions.h"
#include "torrent/net/resolver.h"
#include "torrent/system/thread_pool.h"
#include "utils/instrumentation.h"

namespace torrent {

namespace disk_thread {

system::Thread* thread()                                                                 { return ThreadDisk::thread_disk(); }
std::thread::id thread_id()                                                              { return ThreadDisk::thread_disk()->thread_id(); }

void            callback(std::function<void ()>&& fn)                                    { ThreadDisk::thread_disk()->callback(std::move(fn)); }
void            callback(system::callback_id& id, std::function<void ()>&& fn)           { ThreadDisk::thread_disk()->callback(id, std::move(fn)); }
void            ensure_callback(system::callback_id& id, std::function<void ()>&& fn)    { ThreadDisk::thread_disk()->ensure_callback(id, std::move(fn)); }
void            callback_interrupt(std::function<void ()>&& fn)                          { ThreadDisk::thread_disk()->callback_interrupt(std::move(fn)); }
void            callback_interrupt(system::callback_id& id, std::function<void ()>&& fn) { ThreadDisk::thread_disk()->callback_interrupt(id, std::move(fn)); }

void            replace_callback(system::callback_id& id, std::function<void ()>&& fn)   { ThreadDisk::thread_disk()->replace_callback(id, std::move(fn)); }
void            replace_callback_interrupt(system::callback_id& id, std::function<void ()>&& fn) { ThreadDisk::thread_disk()->replace_callback_interrupt(id, std::move(fn)); }
void            cancel_callback(system::callback_id& id)                                 { ThreadDisk::thread_disk()->cancel_callback(id); }
void            cancel_callbacks(std::initializer_list<std::reference_wrapper<system::callback_id>> ids) { ThreadDisk::thread_disk()->cancel_callbacks(ids); }
void            cancel_callback_and_wait(system::callback_id& id)                        { ThreadDisk::thread_disk()->cancel_callback_and_wait(id); }

} // namespace disk_thread


ThreadDisk* ThreadDisk::m_thread_disk{nullptr};

ThreadDisk::~ThreadDisk() = default;

void
ThreadDisk::create_thread() {
  assert(m_thread_disk == nullptr && "ThreadDisk already created.");

  m_thread_disk = new ThreadDisk;

  m_thread_disk->m_hash_check_queue  = std::make_unique<HashCheckQueue>();
  m_thread_disk->m_chunk_read_pool   = std::make_unique<system::ThreadPool>("rtorrent-read", max_chunk_read_threads);
  m_thread_disk->m_chunk_write_queue = std::make_unique<ChunkWriteQueue>();
}

void
ThreadDisk::destroy_thread() {
  try {
    delete m_thread_disk;
    m_thread_disk = nullptr;
  } catch (...) {
    m_thread_disk = nullptr;
  }
}

ThreadDisk*
ThreadDisk::thread_disk() {
  return m_thread_disk;
}

void
ThreadDisk::init_thread() {
  m_resolver = std::make_unique<net::Resolver>();
  m_state = STATE_INITIALIZED;

  m_instrumentation_index = INSTRUMENTATION_POLLING_DO_POLL_DISK - INSTRUMENTATION_POLLING_DO_POLL;

  m_hash_check_queue->slot_chunk_done() = [](auto hc, const auto& hv) {
      ThreadMain::thread_main()->hash_queue()->chunk_done(hc, hv);
    };

  m_hash_check_queue->slot_wait_until_written() = [this](auto node) { m_chunk_write_queue->wait_until_written(node); };
}

void
ThreadDisk::cleanup_thread() {
  assert(m_hash_check_queue->empty() && "ThreadDisk::cleanup_thread(): m_hash_check_queue not empty.");
}

void
ThreadDisk::call_events() {
  // lt_log_print_locked(torrent::LOG_THREAD_NOTICE, "Got thread_disk tick.");

  // TODO: Consider moving this into timer events instead.
  if ((m_flags & flag_do_shutdown)) {
    if ((m_flags & flag_did_shutdown))
      throw internal_error("Already trigged shutdown.");

    m_flags |= flag_did_shutdown;
    throw shutdown_exception();
  }

  process_callbacks();
}

std::chrono::microseconds
ThreadDisk::next_timeout() {
  return std::chrono::microseconds(10s);
}

} // namespace torrent

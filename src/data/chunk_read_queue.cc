#include "config.h"

#include "data/chunk_read_queue.h"

#include <algorithm>
#include <system_error>

#include "data/memory_chunk.h"
#include "torrent/system/callbacks.h"

namespace torrent {

ChunkReadQueue::~ChunkReadQueue() {
  stop_threads();
}

size_t
ChunkReadQueue::waiting_request_count() {
  auto lock = std::scoped_lock(m_mutex);

  return m_waiting_requests.size();
}

ChunkReadQueue::request_ptr
ChunkReadQueue::read(Chunk* chunk, uint32_t position, uint32_t length, std::function<void()> slot_finished) {
  auto request = std::make_shared<ChunkReadRequest>(chunk->memory_ranges(position, length), std::move(slot_finished));

  {
    auto lock = std::scoped_lock(m_mutex);

    if (m_is_stopping)
      return nullptr;

    m_waiting_requests.push_back(request);
    start_thread_if_needed();

    if (m_threads.empty()) {
      m_waiting_requests.pop_back();
      return nullptr;
    }
  }

  m_request_added.notify_one();
  return request;
}

void
ChunkReadQueue::cancel(const request_ptr& request) {
  request->m_slot_finished = nullptr;

  if (request->is_finished())
    return;

  auto lock = std::scoped_lock(m_mutex);
  auto itr  = std::find(m_waiting_requests.begin(), m_waiting_requests.end(), request);

  if (itr != m_waiting_requests.end())
    m_waiting_requests.erase(itr);
}

void
ChunkReadQueue::stop_threads() {
  {
    auto lock = std::scoped_lock(m_mutex);

    m_is_stopping = true;
    m_waiting_requests.clear();
  }

  m_request_added.notify_all();

  for (auto& thread : m_threads)
    thread.join();

  m_threads.clear();
}

void
ChunkReadQueue::start_thread_if_needed() {
  if (m_waiting_requests.size() <= m_idle_thread_count || m_threads.size() >= max_thread_count)
    return;

  try {
    m_threads.emplace_back([this] { run_read_thread(); });
  } catch (const std::system_error&) {
    // The threads that are already running, if any, do the work.
  }
}

void
ChunkReadQueue::run_read_thread() {
  auto lock = std::unique_lock(m_mutex);

  while (true) {
    m_idle_thread_count++;
    m_request_added.wait(lock, [this] { return m_is_stopping || !m_waiting_requests.empty(); });
    m_idle_thread_count--;

    if (m_is_stopping)
      return;

    auto request = std::move(m_waiting_requests.front());
    m_waiting_requests.pop_front();

    lock.unlock();

    for (const auto& [address, length] : request->m_memory_ranges)
      MemoryChunk::read_into_memory(address, length);

    main_thread::callback([request = std::move(request)] {
        request->m_is_finished = true;

        // The slot may cancel its own request.
        auto slot_finished = std::move(request->m_slot_finished);

        if (slot_finished)
          slot_finished();
      });

    lock.lock();
  }
}

} // namespace torrent

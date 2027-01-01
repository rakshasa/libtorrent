#include "config.h"

#include "test_upload_reader.h"

#include <atomic>
#include <iterator>
#include <random>
#include <thread>
#include <sys/mman.h>

#include "runtime_manager.h"
#include "test/helpers/test_utils.h"
#include "torrent/exceptions.h"
#include "torrent/runtime/memory_manager.h"

CPPUNIT_TEST_SUITE_REGISTRATION(TestUploadReader);

namespace {

constexpr uint32_t block_size       = 16 << 10;
constexpr uint32_t blocks_per_chunk = 256;
constexpr uint32_t chunk_size       = blocks_per_chunk * block_size;
constexpr uint32_t chunk_count      = 16;

constexpr uint32_t blocks_per_read  = torrent::UploadReader::max_read_length / block_size;

// The pages of an anonymous mapping aren't in memory until something reads them, just like those of
// a file that isn't cached.
torrent::Chunk*
create_chunk_not_in_memory([[maybe_unused]] uint32_t index, [[maybe_unused]] int prot_flags) {
  auto* mapped = static_cast<char*>(mmap(nullptr, chunk_size, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0));

  if (mapped == MAP_FAILED)
    throw torrent::internal_error("create_chunk_not_in_memory() mmap failed.");

  auto* chunk = new torrent::Chunk();
  chunk->push_back(torrent::ChunkPart::MAPPED_MMAP,
                   torrent::MemoryChunk(mapped, mapped, mapped + chunk_size, torrent::MemoryChunk::prot_read));

  return chunk;
}

// Some systems can't tell which pages are in memory, or have no way to wait for them. The reader has
// blocks sent at once there, which leaves nothing to test.
bool
can_wait_for_memory() {
  auto chunk = std::unique_ptr<torrent::Chunk>(create_chunk_not_in_memory(0, 0));

  if (chunk->is_incore(0, chunk_size))
    return false;

  return chunk->front().chunk().populate_read_blocking() && chunk->is_incore(0, chunk_size);
}

class BlockingTask : public torrent::system::PoolTask {
public:
  BlockingTask(std::atomic<int>& running, std::atomic<bool>& can_return)
    : m_running(running), m_can_return(can_return) {}

protected:
  void run_task() override {
    m_running++;
    m_can_return.wait(false);
    m_running--;
  }

private:
  std::atomic<int>&  m_running;
  std::atomic<bool>& m_can_return;
};

} // namespace

void
TestUploadReader::setUp() {
  TestFixtureWithMainThread::setUp();

  m_main_thread->test_set_cached_time(0s);
  torrent::runtime::memory_manager()->set_max_memory_usage(uint64_t{1} << 30);

  m_chunk_manager = std::make_unique<torrent::ChunkManager>();

  m_chunk_list = std::make_unique<torrent::ChunkList>();
  m_chunk_list->set_manager(m_chunk_manager.get());
  m_chunk_list->slot_create_chunk() = &create_chunk_not_in_memory;
  m_chunk_list->set_chunk_size(chunk_size);
  m_chunk_list->resize(chunk_count);

  m_chunk_read_pool = std::make_unique<torrent::system::ThreadPool>("test-read", torrent::RuntimeManager::max_chunk_read_threads);

  m_upload_reader = std::make_unique<torrent::UploadReader>();
  m_upload_reader->initialize(m_chunk_list.get(), m_chunk_read_pool.get());
  m_upload_reader->slot_is_valid_block()   = [](const auto& block) {
      return block.index() < chunk_count && block.offset() < chunk_size && block.length() <= chunk_size - block.offset();
    };
  m_upload_reader->slot_next_block_ready() = [this] { m_next_block_ready_calls++; };

  m_requested_blocks.clear();
  m_next_block_ready_calls = 0;
}

void
TestUploadReader::tearDown() {
  m_upload_reader.reset();
  m_chunk_read_pool.reset();

  // Throws if the reader left a chunk mapped.
  m_chunk_list->clear();
  m_chunk_list.reset();
  m_chunk_manager.reset();

  TestFixtureWithMainThread::tearDown();
}

void
TestUploadReader::request_blocks(uint32_t chunk_index, uint32_t first_block, uint32_t block_count) {
  for (uint32_t i = first_block; i < first_block + block_count; i++)
    CPPUNIT_ASSERT(m_requested_blocks.insert_back(torrent::Piece(chunk_index, i * block_size, block_size)));
}

bool
TestUploadReader::is_next_block_ready() {
  return m_upload_reader->is_next_block_ready(m_requested_blocks);
}

// A read may finish before the reader is asked, so keep all threads busy until it has answered.
bool
TestUploadReader::has_to_wait_for_next_block() {
  hold_threads();
  bool is_ready = is_next_block_ready();
  release_threads();

  return !is_ready;
}

void
TestUploadReader::hold_threads() {
  m_can_threads_return = false;

  for (size_t i = 0; i < torrent::RuntimeManager::max_chunk_read_threads; i++)
    m_blocking_tasks.push_back(std::make_shared<BlockingTask>(m_held_threads, m_can_threads_return));

  for (auto& task : m_blocking_tasks)
    CPPUNIT_ASSERT(m_chunk_read_pool->add_task(task));

  CPPUNIT_ASSERT(wait_for_true([&] { return m_held_threads == torrent::RuntimeManager::max_chunk_read_threads; }));
}

void
TestUploadReader::release_threads() {
  m_can_threads_return = true;
  m_can_threads_return.notify_all();

  CPPUNIT_ASSERT(wait_for_true([&] { return m_held_threads == 0; }));
  m_blocking_tasks.clear();
}

// Only asks again when told that the block is ready, as the connection does.
bool
TestUploadReader::wait_until_next_block_is_ready() {
  if (is_next_block_ready())
    return true;

  int calls_before = m_next_block_ready_calls;

  if (!wait_for_true([&] { m_main_thread->test_process_events_without_cached_time(); return m_next_block_ready_calls != calls_before; }))
    return false;

  return is_next_block_ready();
}

void
TestUploadReader::send_next_block() {
  CPPUNIT_ASSERT(wait_until_next_block_is_ready());
  m_requested_blocks.pop_front();
}

bool
TestUploadReader::is_chunk_mapped(uint32_t chunk_index) {
  return (*m_chunk_list)[chunk_index].is_valid();
}

void
TestUploadReader::test_waits_for_block_not_in_memory() {
  if (!can_wait_for_memory())
    return;

  request_blocks(3, 5, 4);

  CPPUNIT_ASSERT(has_to_wait_for_next_block());
  CPPUNIT_ASSERT(m_next_block_ready_calls == 0);

  CPPUNIT_ASSERT(wait_for_true([&] { m_main_thread->test_process_events_without_cached_time(); return m_next_block_ready_calls == 1; }));

  for (int i = 0; i < 4; i++) {
    CPPUNIT_ASSERT(is_next_block_ready());
    CPPUNIT_ASSERT((*m_chunk_list)[3].chunk()->is_incore(m_requested_blocks.front().offset(), block_size));

    m_requested_blocks.pop_front();
  }

  CPPUNIT_ASSERT(m_next_block_ready_calls == 1);
}

void
TestUploadReader::test_block_in_memory_is_ready_at_once() {
  auto chunk = m_chunk_list->get(3, torrent::ChunkList::get_not_hashing);
  chunk.chunk()->front().chunk().populate_read_blocking();

  // The rest of the test needs a system that can wait for the pages.
  if (chunk.chunk()->is_incore(0, chunk_size)) {
    request_blocks(3, 0, blocks_per_chunk);

    CPPUNIT_ASSERT(is_next_block_ready());
    CPPUNIT_ASSERT(m_chunk_read_pool->thread_count() == 0);
  }

  m_chunk_list->release(&chunk, torrent::ChunkList::release_default);
}

void
TestUploadReader::test_asking_again_does_not_read_again() {
  if (!can_wait_for_memory())
    return;

  request_blocks(3, 0, 4);

  hold_threads();

  CPPUNIT_ASSERT(!is_next_block_ready());
  CPPUNIT_ASSERT(!is_next_block_ready());

  // Requested while the read is under way, it is close enough to be a part of it.
  request_blocks(3, 4, 1);

  CPPUNIT_ASSERT(!is_next_block_ready());
  CPPUNIT_ASSERT(m_upload_reader->read_count() == 1);
  CPPUNIT_ASSERT((*m_chunk_list)[3].references() == 1);
  CPPUNIT_ASSERT(m_chunk_read_pool->waiting_task_count() == 1);

  release_threads();
}

void
TestUploadReader::test_reads_more_than_requested() {
  if (!can_wait_for_memory())
    return;

  auto max_read_length = torrent::UploadReader::max_read_length;

  request_blocks(3, 0, 1);

  CPPUNIT_ASSERT(wait_until_next_block_is_ready());
  CPPUNIT_ASSERT(m_upload_reader->has_block(torrent::Piece(3, max_read_length - block_size, block_size)));
  CPPUNIT_ASSERT(!m_upload_reader->has_block(torrent::Piece(3, max_read_length, block_size)));

  auto* chunk = (*m_chunk_list)[3].chunk();

  CPPUNIT_ASSERT(chunk->is_incore(0, max_read_length));
  CPPUNIT_ASSERT(!chunk->is_incore(max_read_length, block_size));

  // Disks that find a block at once are only asked for what is needed.
  m_upload_reader->set_min_read_length(0);

  m_requested_blocks.pop_front();
  request_blocks(3, blocks_per_chunk / 2, 1);

  CPPUNIT_ASSERT(wait_until_next_block_is_ready());
  CPPUNIT_ASSERT(chunk->is_incore(chunk_size / 2, block_size));
  CPPUNIT_ASSERT(!chunk->is_incore(chunk_size / 2 + block_size, block_size));
}

void
TestUploadReader::test_clear_while_reading() {
  if (!can_wait_for_memory())
    return;

  request_blocks(3, 0, 200);
  request_blocks(4, 0, 200);

  CPPUNIT_ASSERT(has_to_wait_for_next_block());

  m_upload_reader->clear();

  CPPUNIT_ASSERT(m_upload_reader->read_count() == 0);
  CPPUNIT_ASSERT(!is_chunk_mapped(3));

  m_chunk_read_pool->stop_threads();
  m_main_thread->test_process_events_without_cached_time();

  CPPUNIT_ASSERT(m_next_block_ready_calls == 0);
}

// The read has finished, and the main thread has yet to be told when the connection is closed.
void
TestUploadReader::test_deleted_before_read_is_received() {
  if (!can_wait_for_memory())
    return;

  request_blocks(3, 0, 4);

  CPPUNIT_ASSERT(has_to_wait_for_next_block());
  CPPUNIT_ASSERT(wait_for_true([&] { return m_chunk_read_pool->waiting_task_count() == 0 && m_chunk_read_pool->idle_thread_count() == m_chunk_read_pool->thread_count(); }));

  m_upload_reader.reset();

  CPPUNIT_ASSERT(!is_chunk_mapped(3));

  m_main_thread->test_process_events_without_cached_time();

  CPPUNIT_ASSERT(m_next_block_ready_calls == 0);
}

// The same block is being read again when the result of the first read is received.
void
TestUploadReader::test_result_of_dropped_read() {
  if (!can_wait_for_memory())
    return;

  request_blocks(3, 0, 4);

  CPPUNIT_ASSERT(has_to_wait_for_next_block());
  CPPUNIT_ASSERT(wait_for_true([&] { return m_chunk_read_pool->waiting_task_count() == 0 && m_chunk_read_pool->idle_thread_count() == m_chunk_read_pool->thread_count(); }));

  m_upload_reader->clear();

  hold_threads();

  CPPUNIT_ASSERT(!is_next_block_ready());

  m_main_thread->test_process_events_without_cached_time();

  CPPUNIT_ASSERT(m_next_block_ready_calls == 0);
  CPPUNIT_ASSERT(!is_next_block_ready());

  release_threads();

  CPPUNIT_ASSERT(wait_until_next_block_is_ready());
  CPPUNIT_ASSERT(m_next_block_ready_calls == 1);
}

// Another read has finished as well, and its result is behind this one.
void
TestUploadReader::test_threads_stopped_when_next_block_is_ready() {
  if (!can_wait_for_memory())
    return;

  m_upload_reader->slot_next_block_ready() = [this] {
      m_next_block_ready_calls++;
      m_chunk_read_pool->stop_threads();
      m_upload_reader->clear();
    };

  request_blocks(3, 0, 1);
  request_blocks(4, 0, 1);

  CPPUNIT_ASSERT(has_to_wait_for_next_block());
  CPPUNIT_ASSERT(wait_for_true([&] { m_main_thread->test_process_events_without_cached_time(); return m_next_block_ready_calls != 0; }));

  m_main_thread->test_process_events_without_cached_time();

  CPPUNIT_ASSERT(m_next_block_ready_calls == 1);
  CPPUNIT_ASSERT(m_chunk_read_pool->thread_count() == 0);

  // Without threads the blocks are left to the sender.
  CPPUNIT_ASSERT(is_next_block_ready());
}

// Closed over and over at any point of the reads, which the main thread receives in between.
void
TestUploadReader::test_cleared_at_any_time() {
  if (!can_wait_for_memory())
    return;

  for (uint32_t i = 0; i < 500; i++) {
    m_requested_blocks.clear();
    request_blocks(i % chunk_count, 0, 4);
    request_blocks((i + 1) % chunk_count, 0, 4);

    is_next_block_ready();

    if (i % 3 == 0)
      std::this_thread::yield();

    if (i % 5 == 0)
      m_main_thread->test_process_events_without_cached_time();

    int calls_before = m_next_block_ready_calls;

    m_upload_reader->clear();
    m_main_thread->test_process_events_without_cached_time();

    CPPUNIT_ASSERT(m_next_block_ready_calls == calls_before);
    CPPUNIT_ASSERT(!is_chunk_mapped(i % chunk_count));
  }
}

// The connection is closed if the peer has gone when the block is written.
void
TestUploadReader::test_deleted_when_next_block_is_ready() {
  if (!can_wait_for_memory())
    return;

  m_upload_reader->slot_next_block_ready() = [this] { m_upload_reader.reset(); };

  request_blocks(3, 0, 4);
  CPPUNIT_ASSERT(has_to_wait_for_next_block());

  CPPUNIT_ASSERT(wait_for_true([&] { m_main_thread->test_process_events_without_cached_time(); return m_upload_reader == nullptr; }));
  CPPUNIT_ASSERT(!is_chunk_mapped(3));
}

void
TestUploadReader::test_cancelled_block_makes_way_for_next() {
  if (!can_wait_for_memory())
    return;

  request_blocks(3, 0, 1);
  request_blocks(7, 0, 1);

  CPPUNIT_ASSERT(has_to_wait_for_next_block());

  m_requested_blocks.pop_front();

  CPPUNIT_ASSERT(wait_until_next_block_is_ready());
  CPPUNIT_ASSERT(!is_chunk_mapped(3));
  CPPUNIT_ASSERT(is_chunk_mapped(7));
}

// The rest of the read is still wanted, although the block that ends it is not.
void
TestUploadReader::test_cancelled_last_block_of_read() {
  if (!can_wait_for_memory())
    return;

  m_upload_reader->set_min_read_length(0);

  // Blocks of the first chunk are left after the ones of the second.
  request_blocks(3, 0, 1);
  request_blocks(4, 0, 2);
  request_blocks(3, 1, 2);

  CPPUNIT_ASSERT(has_to_wait_for_next_block());
  CPPUNIT_ASSERT(m_upload_reader->read_count() == 2);
  CPPUNIT_ASSERT(m_requested_blocks.erase(torrent::Piece(3, 2 * block_size, block_size)));

  while (!m_requested_blocks.empty()) {
    CPPUNIT_ASSERT(wait_until_next_block_is_ready());
    CPPUNIT_ASSERT(m_upload_reader->has_block(m_requested_blocks.front()));
    m_requested_blocks.pop_front();
  }

  // Requested once more, and nothing is left of the old reads.
  request_blocks(5, 0, 1);

  CPPUNIT_ASSERT(wait_until_next_block_is_ready());
  CPPUNIT_ASSERT(m_upload_reader->read_count() == 1);
  CPPUNIT_ASSERT(!is_chunk_mapped(3));
  CPPUNIT_ASSERT(!is_chunk_mapped(4));
}

// Whatever the peer requests and cancels, each block is in memory when it is sent.
void
TestUploadReader::test_random_requests_and_cancels() {
  if (!can_wait_for_memory())
    return;

  std::minstd_rand random(1149);

  uint32_t next_block{};

  for (int i = 0; i < 1500; i++) {
    if (i % 250 == 0)
      m_upload_reader->set_min_read_length(i % 500 == 0 ? 0 : torrent::UploadReader::max_read_length);

    // Runs of blocks, with jumps to other places and back to blocks that may be in the queue already.
    if (random() % 16 == 0)
      next_block = random() % (chunk_count * blocks_per_chunk);

    for (uint32_t count = random() % 4; count != 0; count--) {
      m_requested_blocks.insert_back(torrent::Piece(next_block / blocks_per_chunk, next_block % blocks_per_chunk * block_size, block_size));
      next_block = (next_block + 1) % (chunk_count * blocks_per_chunk);
    }

    if (!m_requested_blocks.empty() && random() % 4 == 0)
      m_requested_blocks.erase(std::next(m_requested_blocks.begin(), random() % m_requested_blocks.size()));

    if (m_requested_blocks.empty() || (random() % 4 != 0 && m_requested_blocks.size() < 200))
      continue;

    CPPUNIT_ASSERT(wait_until_next_block_is_ready());

    auto block = m_requested_blocks.pop_front();

    CPPUNIT_ASSERT(m_upload_reader->has_block(block));
    CPPUNIT_ASSERT((*m_chunk_list)[block.index()].chunk()->is_incore(block.offset(), block.length()));
    CPPUNIT_ASSERT(m_upload_reader->read_count() <= torrent::UploadReader::max_reads_ahead);
  }

  m_upload_reader->clear();

  for (uint32_t i = 0; i < chunk_count; i++)
    CPPUNIT_ASSERT(!is_chunk_mapped(i));
}

void
TestUploadReader::test_next_read_starts_before_it_is_needed() {
  if (!can_wait_for_memory())
    return;

  request_blocks(3, 0, 3 * blocks_per_read);

  for (uint32_t i = 0; i < blocks_per_read; i++)
    send_next_block();

  // Two reads are kept going, the first one made way for the third.
  CPPUNIT_ASSERT(wait_until_next_block_is_ready());
  CPPUNIT_ASSERT(m_upload_reader->read_count() == 2);

  auto* chunk = (*m_chunk_list)[3].chunk();

  CPPUNIT_ASSERT(wait_for_true([&] { return chunk->is_incore(0, 3 * blocks_per_read * block_size); }));
}

void
TestUploadReader::test_requests_alternating_between_chunks() {
  if (!can_wait_for_memory())
    return;

  for (uint32_t i = 0; i < 32; i++) {
    request_blocks(3, i, 1);
    request_blocks(4, i, 1);
  }

  CPPUNIT_ASSERT(has_to_wait_for_next_block());
  CPPUNIT_ASSERT(m_upload_reader->read_count() == 2);

  for (int i = 0; i < 64; i++)
    send_next_block();
}

void
TestUploadReader::test_limits_what_is_read_ahead() {
  if (!can_wait_for_memory())
    return;

  auto max_bytes = torrent::UploadReader::max_requested_bytes_ahead;

  request_blocks(3, 0, blocks_per_chunk);

  CPPUNIT_ASSERT(wait_until_next_block_is_ready());

  auto* chunk = (*m_chunk_list)[3].chunk();

  CPPUNIT_ASSERT(wait_for_true([&] { return chunk->is_incore(0, max_bytes); }));
  CPPUNIT_ASSERT(!chunk->is_incore(max_bytes, block_size));

  // One block from each of many chunks.
  m_upload_reader->clear();
  m_requested_blocks.clear();

  for (uint32_t i = 0; i < chunk_count; i++)
    request_blocks(i, 0, 1);

  CPPUNIT_ASSERT(has_to_wait_for_next_block());
  CPPUNIT_ASSERT(m_upload_reader->read_count() == torrent::UploadReader::max_reads_ahead);
}

void
TestUploadReader::test_keeps_memory_for_downloads() {
  auto* memory_manager = torrent::runtime::memory_manager();

  // Leave half of the memory with less than a chunk to spare.
  auto bytes_used_by_downloads = memory_manager->max_memory_usage() / 2 - chunk_size / 2;
  memory_manager->account_memory_block(bytes_used_by_downloads);

  request_blocks(3, 0, 1);
  request_blocks(4, 0, 1);

  CPPUNIT_ASSERT(wait_until_next_block_is_ready());
  CPPUNIT_ASSERT(is_chunk_mapped(3));
  CPPUNIT_ASSERT(!is_chunk_mapped(4));

  // It is read when its turn comes.
  m_requested_blocks.pop_front();

  CPPUNIT_ASSERT(wait_until_next_block_is_ready());
  CPPUNIT_ASSERT(!is_chunk_mapped(3));
  CPPUNIT_ASSERT(is_chunk_mapped(4));

  memory_manager->release_memory_block(bytes_used_by_downloads);
}

void
TestUploadReader::test_reads_dropped_block_again() {
  if (!can_wait_for_memory())
    return;

  request_blocks(3, 0, 4);
  send_next_block();

  auto& mapping = (*m_chunk_list)[3].chunk()->front().chunk();
  CPPUNIT_ASSERT(madvise(mapping.begin(), chunk_size, MADV_DONTNEED) == 0);

  // Not checked for every block of a peer that is being served without delay.
  CPPUNIT_ASSERT(is_next_block_ready());

  m_main_thread->test_add_cached_time(torrent::UploadReader::max_unchecked_read_age);

  CPPUNIT_ASSERT(has_to_wait_for_next_block());
  CPPUNIT_ASSERT(wait_until_next_block_is_ready());
}

void
TestUploadReader::test_invalid_block_is_left_to_the_sender() {
  request_blocks(chunk_count, 0, 1);

  CPPUNIT_ASSERT(is_next_block_ready());
  CPPUNIT_ASSERT(m_upload_reader->read_count() == 0);
}

// The end of this block, calculated in 32 bits, is in the middle of what was read.
void
TestUploadReader::test_invalid_block_is_not_looked_for_in_an_old_read() {
  request_blocks(3, 0, 1);
  send_next_block();

  m_main_thread->test_add_cached_time(torrent::UploadReader::max_unchecked_read_age);

  CPPUNIT_ASSERT(m_requested_blocks.insert_back(torrent::Piece(3, -block_size, 2 * block_size)));
  CPPUNIT_ASSERT(is_next_block_ready());
  CPPUNIT_ASSERT(m_upload_reader->read_count() == 0);
}

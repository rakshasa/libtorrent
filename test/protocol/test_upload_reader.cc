#include "config.h"

#include "test_upload_reader.h"

#include <mutex>
#include <sys/mman.h>

#include "data/thread_disk.h"
#include "test/helpers/test_utils.h"
#include "torrent/exceptions.h"
#include "torrent/runtime/memory_manager.h"
#include "torrent/runtime/socket_manager.h"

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

  torrent::MemoryChunk::read_into_memory(chunk->front().chunk().begin(), chunk_size);

  return chunk->is_incore(0, chunk_size);
}

class WaitingTask : public torrent::system::PoolTask {
public:
  WaitingTask(std::mutex& mutex) : m_mutex(mutex) {}

protected:
  void                run_task() override       { auto lock = std::scoped_lock(m_mutex); }
  void                event_finished() override {}

private:
  std::mutex&         m_mutex;
};

} // namespace

void
TestUploadReader::setUp() {
  TestFixtureWithMainThread::setUp();

  m_main_thread->test_set_cached_time(0s);
  torrent::runtime::memory_manager()->set_max_memory_usage(uint64_t{1} << 30);
  torrent::runtime::socket_manager()->set_max_size_and_adjust(1024);

  m_chunk_manager = std::make_unique<torrent::ChunkManager>();

  m_chunk_list = std::make_unique<torrent::ChunkList>();
  m_chunk_list->set_manager(m_chunk_manager.get());
  m_chunk_list->slot_create_chunk() = &create_chunk_not_in_memory;
  m_chunk_list->set_chunk_size(chunk_size);
  m_chunk_list->resize(chunk_count);

  m_chunk_read_pool = std::make_unique<torrent::system::ThreadPool>("test-read", torrent::ThreadDisk::max_chunk_read_threads);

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

// Only asks again when told that the block is ready, as the connection does.
bool
TestUploadReader::wait_until_next_block_is_ready() {
  if (is_next_block_ready())
    return true;

  int calls_before = m_next_block_ready_calls;

  if (!wait_for_true([&] { m_main_thread->test_poll_events_without_cached_time(); return m_next_block_ready_calls != calls_before; }))
    return false;

  return is_next_block_ready();
}

void
TestUploadReader::send_next_block() {
  CPPUNIT_ASSERT(wait_until_next_block_is_ready());
  m_requested_blocks.pop_front();
}

std::shared_ptr<torrent::ChunkReadTask>
TestUploadReader::hand_over_next_block() {
  CPPUNIT_ASSERT(m_upload_reader->can_hand_over_next_block(m_requested_blocks));

  return m_upload_reader->hand_over_block(m_requested_blocks.pop_front());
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

  CPPUNIT_ASSERT(!is_next_block_ready());
  CPPUNIT_ASSERT(m_next_block_ready_calls == 0);

  CPPUNIT_ASSERT(wait_for_true([&] { m_main_thread->test_poll_events_without_cached_time(); return m_next_block_ready_calls == 1; }));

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
  torrent::MemoryChunk::read_into_memory(chunk.chunk()->front().chunk().begin(), chunk_size);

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

  CPPUNIT_ASSERT(!is_next_block_ready());
  CPPUNIT_ASSERT(!is_next_block_ready());

  // Requested while the read is under way, it is close enough to be a part of it.
  request_blocks(3, 4, 1);

  CPPUNIT_ASSERT(!is_next_block_ready());
  CPPUNIT_ASSERT(m_upload_reader->read_count() == 1);
  CPPUNIT_ASSERT((*m_chunk_list)[3].references() == 1);
  CPPUNIT_ASSERT(m_chunk_read_pool->thread_count() == 1);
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

  CPPUNIT_ASSERT(!is_next_block_ready());

  m_upload_reader->clear();

  CPPUNIT_ASSERT(m_upload_reader->read_count() == 0);
  CPPUNIT_ASSERT(!is_chunk_mapped(3));

  m_chunk_read_pool->stop_threads();
  m_main_thread->test_poll_events_without_cached_time();

  CPPUNIT_ASSERT(m_next_block_ready_calls == 0);
}

// The connection is closed if the peer has gone when the block is written.
void
TestUploadReader::test_deleted_when_next_block_is_ready() {
  if (!can_wait_for_memory())
    return;

  m_upload_reader->slot_next_block_ready() = [this] { m_upload_reader.reset(); };

  request_blocks(3, 0, 4);
  CPPUNIT_ASSERT(!is_next_block_ready());

  CPPUNIT_ASSERT(wait_for_true([&] { m_main_thread->test_poll_events_without_cached_time(); return m_upload_reader == nullptr; }));
  CPPUNIT_ASSERT(!is_chunk_mapped(3));
}

void
TestUploadReader::test_cancelled_block_makes_way_for_next() {
  if (!can_wait_for_memory())
    return;

  request_blocks(3, 0, 1);
  request_blocks(7, 0, 1);

  CPPUNIT_ASSERT(!is_next_block_ready());

  m_requested_blocks.pop_front();

  CPPUNIT_ASSERT(wait_until_next_block_is_ready());
  CPPUNIT_ASSERT(!is_chunk_mapped(3));
  CPPUNIT_ASSERT(is_chunk_mapped(7));
}

void
TestUploadReader::test_read_of_handed_over_block_is_kept() {
  if (!can_wait_for_memory())
    return;

  request_blocks(3, 0, 2);
  request_blocks(7, 0, 1);

  auto read = hand_over_next_block();

  CPPUNIT_ASSERT(read != nullptr);
  CPPUNIT_ASSERT(hand_over_next_block() == read);

  // Nobody else has requested anything from the first chunk.
  auto next_read = hand_over_next_block();

  CPPUNIT_ASSERT(next_read != nullptr);
  CPPUNIT_ASSERT(next_read != read);
  CPPUNIT_ASSERT(is_chunk_mapped(3));

  CPPUNIT_ASSERT(wait_for_true([&] { return read->is_read() && next_read->is_read(); }));
  CPPUNIT_ASSERT((*m_chunk_list)[3].chunk()->is_incore(0, 2 * block_size));

  CPPUNIT_ASSERT(wait_for_true([&] {
      m_main_thread->test_poll_events_without_cached_time();
      return read->is_finished() && next_read->is_finished();
    }));

  // The sender hasn't been told, it waits by itself.
  CPPUNIT_ASSERT(m_next_block_ready_calls == 0);

  request_blocks(7, 1, 1);

  CPPUNIT_ASSERT(hand_over_next_block() == nullptr);
  CPPUNIT_ASSERT(!is_chunk_mapped(3));
}

void
TestUploadReader::test_limits_reads_handed_over() {
  if (!can_wait_for_memory())
    return;

  auto max_reads = torrent::UploadReader::max_reads_handed_over;

  for (int i = 0; i < max_reads + 1; i++)
    request_blocks(i, 0, 1);

  // Keep the threads from reading any of them.
  std::mutex mutex;
  auto       lock = std::unique_lock(mutex);

  for (size_t i = 0; i < torrent::ThreadDisk::max_chunk_read_threads; i++)
    CPPUNIT_ASSERT(m_chunk_read_pool->add_task(std::make_shared<WaitingTask>(mutex)));

  for (int i = 0; i < max_reads; i++)
    CPPUNIT_ASSERT(hand_over_next_block() != nullptr);

  CPPUNIT_ASSERT(!m_upload_reader->can_hand_over_next_block(m_requested_blocks));
  CPPUNIT_ASSERT(m_next_block_ready_calls == 0);

  lock.unlock();

  CPPUNIT_ASSERT(wait_for_true([&] { m_main_thread->test_poll_events_without_cached_time(); return m_next_block_ready_calls != 0; }));
  CPPUNIT_ASSERT(m_upload_reader->can_hand_over_next_block(m_requested_blocks));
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

  CPPUNIT_ASSERT(!is_next_block_ready());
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

  CPPUNIT_ASSERT(!is_next_block_ready());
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

  CPPUNIT_ASSERT(!is_next_block_ready());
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

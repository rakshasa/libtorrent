#include "config.h"

#include "test_chunk_read_queue.h"

#include <cstdlib>
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

#include "data/chunk_read_queue.h"
#include "test/helpers/test_utils.h"

CPPUNIT_TEST_SUITE_NAMED_REGISTRATION(TestChunkReadQueue, "data");

namespace {

constexpr uint32_t file_part_size = 256 << 10;

// A chunk that lies in two files, neither of which starts or ends at a page boundary.
std::unique_ptr<torrent::Chunk>
create_chunk_of_two_files() {
  auto chunk = std::make_unique<torrent::Chunk>();

  for (int file_index = 0; file_index < 2; file_index++) {
    char path[] = "test_chunk_read_queue.XXXXXX";
    int  fd     = mkstemp(path);

    CPPUNIT_ASSERT(fd != -1);
    CPPUNIT_ASSERT(unlink(path) == 0);

    std::vector<char> contents(100 + file_part_size, 'a' + file_index);

    CPPUNIT_ASSERT(write(fd, contents.data(), contents.size()) == static_cast<ssize_t>(contents.size()));

#ifdef POSIX_FADV_DONTNEED
    fsync(fd);
    posix_fadvise(fd, 0, 0, POSIX_FADV_DONTNEED);
#endif

    auto mapped = static_cast<char*>(mmap(nullptr, contents.size(), PROT_READ, MAP_SHARED, fd, 0));

    CPPUNIT_ASSERT(mapped != MAP_FAILED);
    close(fd);

    chunk->push_back(torrent::ChunkPart::MAPPED_MMAP,
                     torrent::MemoryChunk(mapped, mapped + 100, mapped + contents.size(), torrent::MemoryChunk::prot_read));
  }

  return chunk;
}

} // namespace

void
TestChunkReadQueue::test_reads_file_into_memory() {
  torrent::ChunkReadQueue read_queue;

  auto chunk            = create_chunk_of_two_files();
  bool is_slot_called   = false;
  auto position         = file_part_size - 50000;
  auto request          = read_queue.read(chunk.get(), position, 100000, [&] { is_slot_called = true; });

  CPPUNIT_ASSERT(request != nullptr);
  CPPUNIT_ASSERT(wait_for_true([&] { return chunk->is_incore(position, 100000); }));

  // The main thread hasn't been told yet.
  CPPUNIT_ASSERT(!request->is_finished());
  CPPUNIT_ASSERT(!is_slot_called);

  CPPUNIT_ASSERT(wait_for_true([&] { m_main_thread->test_process_events_without_cached_time(); return request->is_finished(); }));
  CPPUNIT_ASSERT(is_slot_called);
}

void
TestChunkReadQueue::test_cancelled_request_does_not_call_slot() {
  torrent::ChunkReadQueue read_queue;

  auto chunk          = create_chunk_of_two_files();
  bool is_slot_called = false;
  auto request        = read_queue.read(chunk.get(), 0, 1000, [&] { is_slot_called = true; });

  // Cancel after the read, before the main thread is told about it.
  CPPUNIT_ASSERT(wait_for_true([&] { return chunk->is_incore(0, 1000); }));
  read_queue.cancel(request);
  read_queue.stop_threads();

  m_main_thread->test_process_events_without_cached_time();

  CPPUNIT_ASSERT(!is_slot_called);
}

void
TestChunkReadQueue::test_slot_may_cancel_its_own_request() {
  torrent::ChunkReadQueue read_queue;

  auto chunk          = create_chunk_of_two_files();
  bool is_slot_called = false;

  torrent::ChunkReadQueue::request_ptr request;

  request = read_queue.read(chunk.get(), 0, 1000, [&] {
      read_queue.cancel(request);
      request        = nullptr;
      is_slot_called = true;
    });

  CPPUNIT_ASSERT(wait_for_true([&] { m_main_thread->test_process_events_without_cached_time(); return is_slot_called; }));
}

void
TestChunkReadQueue::test_chunk_unmapped_while_being_read() {
  torrent::ChunkReadQueue read_queue;

  std::vector<torrent::ChunkReadQueue::request_ptr> requests;

  for (int i = 0; i < 100; i++) {
    auto chunk = create_chunk_of_two_files();

    requests.push_back(read_queue.read(chunk.get(), 0, 2 * file_part_size, [] {}));
  }

  CPPUNIT_ASSERT(wait_for_true([&] {
      m_main_thread->test_process_events_without_cached_time();
      return std::all_of(requests.begin(), requests.end(), [](auto& request) { return request->is_finished(); });
    }));
}

void
TestChunkReadQueue::test_more_requests_than_threads() {
  torrent::ChunkReadQueue read_queue;

  auto   chunk                = create_chunk_of_two_files();
  size_t request_count        = 10 * torrent::ChunkReadQueue::max_thread_count;
  size_t finished_slots_count = 0;

  CPPUNIT_ASSERT(read_queue.thread_count() == 0);

  for (size_t i = 0; i < request_count; i++)
    CPPUNIT_ASSERT(read_queue.read(chunk.get(), i * 4096, 4096, [&] { finished_slots_count++; }) != nullptr);

  CPPUNIT_ASSERT(wait_for_true([&] { m_main_thread->test_process_events_without_cached_time(); return finished_slots_count == request_count; }));
  CPPUNIT_ASSERT(read_queue.thread_count() <= torrent::ChunkReadQueue::max_thread_count);
  CPPUNIT_ASSERT(read_queue.waiting_request_count() == 0);
}

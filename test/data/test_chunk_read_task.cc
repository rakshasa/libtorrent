#include "config.h"

#include "test_chunk_read_task.h"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

#include "data/chunk_read_task.h"
#include "test/helpers/test_utils.h"
#include "torrent/runtime/socket_manager.h"

CPPUNIT_TEST_SUITE_NAMED_REGISTRATION(TestChunkReadTask, "data");

namespace {

constexpr uint32_t file_part_size = 256 << 10;

// A chunk that lies in two files, neither of which starts or ends at a page boundary.
std::unique_ptr<torrent::Chunk>
create_chunk_of_two_files() {
  auto chunk = std::make_unique<torrent::Chunk>();

  for (int file_index = 0; file_index < 2; file_index++) {
    char path[] = "test_chunk_read_task.XXXXXX";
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
TestChunkReadTask::setUp() {
  TestFixtureWithMainThread::setUp();

  torrent::runtime::socket_manager()->set_max_size_and_adjust(1024);
}

void
TestChunkReadTask::test_reads_file_into_memory() {
  torrent::system::ThreadPool read_pool("test-read", 1);

  auto chunk          = create_chunk_of_two_files();
  bool is_slot_called = false;
  auto position       = file_part_size - 50000;
  auto task           = std::make_shared<torrent::ChunkReadTask>(chunk.get(), position, 100000, [&] { is_slot_called = true; });

  CPPUNIT_ASSERT(read_pool.add_task(task));
  CPPUNIT_ASSERT(wait_for_true([&] { return chunk->is_incore(position, 100000); }));

  // The main thread hasn't received it yet.
  CPPUNIT_ASSERT(!task->is_finished());
  CPPUNIT_ASSERT(!is_slot_called);

  CPPUNIT_ASSERT(wait_for_true([&] { m_main_thread->test_poll_events_without_cached_time(); return task->is_finished(); }));
  CPPUNIT_ASSERT(is_slot_called);
}

void
TestChunkReadTask::test_calls_when_read_without_the_main_thread() {
  torrent::system::ThreadPool read_pool("test-read", 1);

  auto             chunk = create_chunk_of_two_files();
  std::atomic<int> first_calls{};
  std::atomic<int> second_calls{};
  auto             task  = std::make_shared<torrent::ChunkReadTask>(chunk.get(), 0, 100000, [] {});

  CPPUNIT_ASSERT(!task->is_read());
  CPPUNIT_ASSERT(task->call_when_read([&]() {
      first_calls++;
    }));
  CPPUNIT_ASSERT(task->call_when_read([&]() {
      second_calls++;
    }));

  CPPUNIT_ASSERT(read_pool.add_task(task));
  CPPUNIT_ASSERT(wait_for_true([&] { return second_calls == 1; }));

  CPPUNIT_ASSERT(chunk->is_incore(0, 100000));
  CPPUNIT_ASSERT(task->is_read());
  CPPUNIT_ASSERT(!task->is_finished());

  CPPUNIT_ASSERT(!task->call_when_read([&]() {
      second_calls++;
    }));

  CPPUNIT_ASSERT(wait_for_true([&] { m_main_thread->test_poll_events_without_cached_time(); return task->is_finished(); }));
  CPPUNIT_ASSERT(first_calls == 0);
  CPPUNIT_ASSERT(second_calls == 1);
}

void
TestChunkReadTask::test_cancelled_task_does_not_call_slot() {
  torrent::system::ThreadPool read_pool("test-read", 1);

  auto chunk          = create_chunk_of_two_files();
  bool is_slot_called = false;
  auto task           = std::make_shared<torrent::ChunkReadTask>(chunk.get(), 0, 1000, [&] { is_slot_called = true; });

  CPPUNIT_ASSERT(read_pool.add_task(task));

  // Cancel after the read, before the main thread receives it.
  CPPUNIT_ASSERT(wait_for_true([&] { return read_pool.idle_thread_count() == 1; }));
  CPPUNIT_ASSERT(wait_for_true([&] { return chunk->is_incore(0, 1000); }));
  read_pool.cancel_task(task);

  m_main_thread->test_poll_events_without_cached_time();

  CPPUNIT_ASSERT(!is_slot_called);
}

void
TestChunkReadTask::test_chunk_unmapped_while_being_read() {
  torrent::system::ThreadPool read_pool("test-read", 8);

  std::vector<std::shared_ptr<torrent::ChunkReadTask>> tasks;

  for (int i = 0; i < 100; i++) {
    auto chunk = create_chunk_of_two_files();

    tasks.push_back(std::make_shared<torrent::ChunkReadTask>(chunk.get(), 0, 2 * file_part_size, [] {}));
    CPPUNIT_ASSERT(read_pool.add_task(tasks.back()));
  }

  CPPUNIT_ASSERT(wait_for_true([&] {
      m_main_thread->test_poll_events_without_cached_time();
      return std::all_of(tasks.begin(), tasks.end(), [](auto& task) { return task->is_finished(); });
    }));
}

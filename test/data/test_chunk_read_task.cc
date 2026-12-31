#include "config.h"

#include "test_chunk_read_task.h"

#include <algorithm>
#include <atomic>
#include <fcntl.h>
#include <stdlib.h>
#include <thread>
#include <sys/mman.h>
#include <unistd.h>

#include "data/chunk_read_task.h"
#include "test/helpers/test_utils.h"
#include "torrent/system/callbacks.h"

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

    auto* mapped = static_cast<char*>(mmap(nullptr, contents.size(), PROT_READ, MAP_SHARED, fd, 0));

    CPPUNIT_ASSERT(mapped != MAP_FAILED);
    close(fd);

    chunk->push_back(torrent::ChunkPart::MAPPED_MMAP,
                     torrent::MemoryChunk(mapped, mapped + 100, mapped + contents.size(), torrent::MemoryChunk::prot_read));
  }

  return chunk;
}

void
set_and_notify(std::atomic<bool>& flag) {
  flag = true;
  flag.notify_all();
}

} // namespace

void
TestChunkReadTask::test_reads_file_into_memory() {
  torrent::system::ThreadPool read_pool("test-read", 1);

  std::atomic<std::thread::id> slot_thread_id;

  auto chunk    = create_chunk_of_two_files();
  auto position = file_part_size - 50000;
  auto task     = std::make_shared<torrent::ChunkReadTask>(chunk.get(), position, 100000, [&] { slot_thread_id = std::this_thread::get_id(); });

  CPPUNIT_ASSERT(!task->is_finished());
  CPPUNIT_ASSERT(read_pool.add_task(task));
  CPPUNIT_ASSERT(wait_for_true([&] { return slot_thread_id.load() != std::thread::id(); }));

  CPPUNIT_ASSERT(task->is_finished());
  CPPUNIT_ASSERT(chunk->is_incore(position, 100000));
  CPPUNIT_ASSERT(slot_thread_id.load() != std::this_thread::get_id());
}

void
TestChunkReadTask::test_cancelled_before_it_is_read() {
  torrent::system::ThreadPool read_pool("test-read", 1);

  std::atomic<bool> can_return{};
  std::atomic<int>  slot_calls{};

  auto chunk_1 = create_chunk_of_two_files();
  auto chunk_2 = create_chunk_of_two_files();
  auto task_1  = std::make_shared<torrent::ChunkReadTask>(chunk_1.get(), 0, 1000, [&] { can_return.wait(false); });
  auto task_2  = std::make_shared<torrent::ChunkReadTask>(chunk_2.get(), 0, 1000, [&] { slot_calls++; });
  auto task_3  = std::make_shared<torrent::ChunkReadTask>(chunk_1.get(), 0, 1000, [&] { slot_calls++; });

  CPPUNIT_ASSERT(read_pool.add_task(task_1));
  CPPUNIT_ASSERT(read_pool.add_task(task_2));
  CPPUNIT_ASSERT(read_pool.add_task(task_3));

  task_2->cancel();
  chunk_2.reset();

  set_and_notify(can_return);

  CPPUNIT_ASSERT(wait_for_true([&] { return read_pool.idle_thread_count() == 1; }));
  CPPUNIT_ASSERT(task_1->is_finished());
  CPPUNIT_ASSERT(!task_2->is_finished());
  CPPUNIT_ASSERT(task_3->is_finished());
  CPPUNIT_ASSERT(slot_calls == 1);
}

// Neither cancelling nor letting go of the task waits for the thread that has it.
void
TestChunkReadTask::test_cancelled_while_it_is_run() {
  torrent::system::ThreadPool read_pool("test-read", 1);

  std::atomic<bool> is_in_slot{};
  std::atomic<bool> can_return{};

  auto chunk     = create_chunk_of_two_files();
  auto task      = std::make_shared<torrent::ChunkReadTask>(chunk.get(), 0, 1000, [&] { is_in_slot = true; can_return.wait(false); });
  auto weak_task = std::weak_ptr<torrent::ChunkReadTask>(task);

  CPPUNIT_ASSERT(read_pool.add_task(task));
  CPPUNIT_ASSERT(wait_for_true([&] { return is_in_slot.load(); }));
  CPPUNIT_ASSERT(task->is_finished());

  task->cancel();
  task.reset();
  chunk.reset();

  CPPUNIT_ASSERT(!weak_task.expired());

  set_and_notify(can_return);

  CPPUNIT_ASSERT(wait_for_true([&] { return weak_task.expired(); }));
}

// What a slot has queued on the main thread may be all that is left of a pool.
void
TestChunkReadTask::test_result_after_pool_is_deleted() {
  auto read_pool = std::make_unique<torrent::system::ThreadPool>("test-read", 1);

  int result_count{};

  auto chunk = create_chunk_of_two_files();
  auto task  = std::make_shared<torrent::ChunkReadTask>(chunk.get(), 0, 1000, [&] {
      torrent::main_thread::callback([&] { result_count++; });
    });

  CPPUNIT_ASSERT(read_pool->add_task(task));
  CPPUNIT_ASSERT(wait_for_true([&] { return read_pool->idle_thread_count() == 1; }));

  read_pool.reset();

  CPPUNIT_ASSERT(result_count == 0);

  m_main_thread->test_process_events_without_cached_time();

  CPPUNIT_ASSERT(result_count == 1);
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
      return std::all_of(tasks.begin(), tasks.end(), [](auto& task) { return task->is_finished(); });
    }));
}

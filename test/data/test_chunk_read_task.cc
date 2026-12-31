#include "config.h"

#include "test_chunk_read_task.h"

#include <algorithm>
#include <atomic>
#include <fcntl.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <unistd.h>

#include "data/chunk_read_task.h"
#include "test/helpers/test_utils.h"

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

// The thread of the pool waits before the read, and again after it has queued the result.
class BlockedReadTask : public torrent::ChunkReadTask {
public:
  using torrent::ChunkReadTask::ChunkReadTask;

  std::atomic<bool> is_running{};
  std::atomic<bool> can_read{};
  std::atomic<bool> has_read{};

  // Not a member, as the task may be deleted as soon as this is true.
  std::atomic<bool>* can_return{};

protected:
  void run_task() override {
    is_running = true;
    can_read.wait(false);

    torrent::ChunkReadTask::run_task();

    has_read = true;

    if (can_return != nullptr)
      can_return->wait(false);
  }
};

void
set_and_notify(std::atomic<bool>& flag) {
  flag = true;
  flag.notify_all();
}

} // namespace

void
TestChunkReadTask::test_reads_file_into_memory() {
  torrent::system::ThreadPool read_pool("test-read", 1);

  bool is_slot_called{};

  auto chunk    = create_chunk_of_two_files();
  auto position = file_part_size - 50000;
  auto task     = std::make_shared<torrent::ChunkReadTask>(chunk.get(), position, 100000, [&] { is_slot_called = true; });

  CPPUNIT_ASSERT(read_pool.add_task(task));
  CPPUNIT_ASSERT(wait_for_true([&] { return chunk->is_incore(position, 100000); }));

  // The main thread hasn't received it yet.
  CPPUNIT_ASSERT(!task->is_finished());
  CPPUNIT_ASSERT(!is_slot_called);

  CPPUNIT_ASSERT(wait_for_true([&] { m_main_thread->test_process_events_without_cached_time(); return task->is_finished(); }));
  CPPUNIT_ASSERT(is_slot_called);
}

void
TestChunkReadTask::test_cancelled_task_does_not_call_slot() {
  torrent::system::ThreadPool read_pool("test-read", 1);

  bool is_slot_called{};

  auto chunk = create_chunk_of_two_files();
  auto task  = std::make_shared<torrent::ChunkReadTask>(chunk.get(), 0, 1000, [&] { is_slot_called = true; });

  CPPUNIT_ASSERT(read_pool.add_task(task));

  // Cancel after the read, before the main thread receives it.
  CPPUNIT_ASSERT(wait_for_true([&] { return read_pool.idle_thread_count() == 1; }));
  CPPUNIT_ASSERT(wait_for_true([&] { return chunk->is_incore(0, 1000); }));
  task->cancel();

  m_main_thread->test_process_events_without_cached_time();

  CPPUNIT_ASSERT(!is_slot_called);
  CPPUNIT_ASSERT(!task->is_finished());
  CPPUNIT_ASSERT(task.use_count() == 1);
}

// The result is queued after the task was cancelled and the chunk unmapped.
void
TestChunkReadTask::test_cancelled_while_being_read() {
  torrent::system::ThreadPool read_pool("test-read", 1);

  bool is_slot_called{};

  auto chunk = create_chunk_of_two_files();
  auto task  = std::make_shared<BlockedReadTask>(chunk.get(), 0, 1000, [&] { is_slot_called = true; });

  auto position = read_pool.add_task(task);

  CPPUNIT_ASSERT(wait_for_true([&] { return task->is_running.load(); }));

  task->cancel();
  read_pool.cancel_task(position);
  chunk.reset();

  set_and_notify(task->can_read);

  CPPUNIT_ASSERT(wait_for_true([&] { return read_pool.idle_thread_count() == 1; }));
  CPPUNIT_ASSERT(task->has_read);

  m_main_thread->test_process_events_without_cached_time();

  CPPUNIT_ASSERT(!is_slot_called);
  CPPUNIT_ASSERT(!task->is_finished());
}

// The slot may cancel both its own task and one that has finished at the same time.
void
TestChunkReadTask::test_cancelled_by_slot() {
  torrent::system::ThreadPool read_pool("test-read", 1);

  std::shared_ptr<torrent::ChunkReadTask> task_1;
  std::shared_ptr<torrent::ChunkReadTask> task_2;

  int slot_calls{};

  auto cancel_both = [&] {
      slot_calls++;

      task_1->cancel();
      task_2->cancel();
      task_1.reset();
      task_2.reset();
    };

  auto chunk = create_chunk_of_two_files();

  task_1 = std::make_shared<torrent::ChunkReadTask>(chunk.get(), 0, 1000, cancel_both);
  task_2 = std::make_shared<torrent::ChunkReadTask>(chunk.get(), 0, 1000, cancel_both);

  CPPUNIT_ASSERT(read_pool.add_task(task_1));
  CPPUNIT_ASSERT(read_pool.add_task(task_2));
  CPPUNIT_ASSERT(wait_for_true([&] { return read_pool.waiting_task_count() == 0 && read_pool.idle_thread_count() == 1; }));

  m_main_thread->test_process_events_without_cached_time();

  CPPUNIT_ASSERT(slot_calls == 1);
  CPPUNIT_ASSERT(task_1 == nullptr);
}

void
TestChunkReadTask::test_add_task_in_slot() {
  torrent::system::ThreadPool read_pool("test-read", 1);

  bool is_slot_called{};

  auto chunk  = create_chunk_of_two_files();
  auto task_2 = std::make_shared<torrent::ChunkReadTask>(chunk.get(), 0, 1000, [&] { is_slot_called = true; });
  auto task_1 = std::make_shared<torrent::ChunkReadTask>(chunk.get(), 0, 1000, [&] { read_pool.add_task(task_2); });

  CPPUNIT_ASSERT(read_pool.add_task(task_1));
  CPPUNIT_ASSERT(wait_for_true([&] { m_main_thread->test_process_events_without_cached_time(); return is_slot_called; }));
  CPPUNIT_ASSERT(task_1->is_finished());
  CPPUNIT_ASSERT(task_2->is_finished());
}

// The other task has finished as well, and its result is behind this one.
void
TestChunkReadTask::test_stop_threads_in_slot() {
  torrent::system::ThreadPool read_pool("test-read", 1);

  bool is_slot_2_called{};

  auto chunk  = create_chunk_of_two_files();
  auto task_2 = std::make_shared<torrent::ChunkReadTask>(chunk.get(), 0, 1000, [&] { is_slot_2_called = true; });
  auto task_1 = std::make_shared<torrent::ChunkReadTask>(chunk.get(), 0, 1000, [&] {
      read_pool.stop_threads();
      task_2->cancel();
    });

  CPPUNIT_ASSERT(read_pool.add_task(task_1));
  CPPUNIT_ASSERT(read_pool.add_task(task_2));
  CPPUNIT_ASSERT(wait_for_true([&] { return read_pool.waiting_task_count() == 0 && read_pool.idle_thread_count() == 1; }));

  m_main_thread->test_process_events_without_cached_time();

  CPPUNIT_ASSERT(task_1->is_finished());
  CPPUNIT_ASSERT(!task_2->is_finished());
  CPPUNIT_ASSERT(!is_slot_2_called);
  CPPUNIT_ASSERT(read_pool.thread_count() == 0);
  CPPUNIT_ASSERT(!read_pool.add_task(task_2));
}

// The main thread is done with the task while the pool still has it, so the pool deletes it.
void
TestChunkReadTask::test_deleted_by_pool() {
  torrent::system::ThreadPool read_pool("test-read", 1);

  bool is_slot_called{};

  auto chunk     = create_chunk_of_two_files();
  auto task      = std::make_shared<BlockedReadTask>(chunk.get(), 0, 1000, [&] { is_slot_called = true; });
  auto weak_task = std::weak_ptr<BlockedReadTask>(task);

  std::atomic<bool> can_return{};

  task->can_return = &can_return;
  task->can_read   = true;

  CPPUNIT_ASSERT(read_pool.add_task(task));
  CPPUNIT_ASSERT(wait_for_true([&] { m_main_thread->test_process_events_without_cached_time(); return is_slot_called; }));
  CPPUNIT_ASSERT(task->is_finished());

  task.reset();
  CPPUNIT_ASSERT(!weak_task.expired());

  set_and_notify(can_return);

  CPPUNIT_ASSERT(wait_for_true([&] { return weak_task.expired(); }));
}

// A result may be waiting for the main thread when the pool is gone.
void
TestChunkReadTask::test_received_after_pool_is_deleted() {
  auto read_pool = std::make_unique<torrent::system::ThreadPool>("test-read", 1);

  int slot_calls{};

  auto chunk  = create_chunk_of_two_files();
  auto task_1 = std::make_shared<torrent::ChunkReadTask>(chunk.get(), 0, 1000, [&] { slot_calls++; });
  auto task_2 = std::make_shared<torrent::ChunkReadTask>(chunk.get(), 0, 1000, [&] { slot_calls++; });

  CPPUNIT_ASSERT(read_pool->add_task(task_1));
  CPPUNIT_ASSERT(read_pool->add_task(task_2));
  CPPUNIT_ASSERT(wait_for_true([&] { return read_pool->waiting_task_count() == 0 && read_pool->idle_thread_count() == 1; }));

  read_pool.reset();
  task_2->cancel();

  CPPUNIT_ASSERT(slot_calls == 0);

  m_main_thread->test_process_events_without_cached_time();

  CPPUNIT_ASSERT(slot_calls == 1);
  CPPUNIT_ASSERT(task_1->is_finished());
  CPPUNIT_ASSERT(!task_2->is_finished());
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
      m_main_thread->test_process_events_without_cached_time();
      return std::all_of(tasks.begin(), tasks.end(), [](auto& task) { return task->is_finished(); });
    }));
}

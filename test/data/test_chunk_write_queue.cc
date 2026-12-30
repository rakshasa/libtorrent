#include "config.h"

#include "test_chunk_write_queue.h"

#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <unistd.h>

#include "test/helpers/test_utils.h"

// The queue takes no blocks on other systems.
#ifdef __linux__

CPPUNIT_TEST_SUITE_NAMED_REGISTRATION(test_chunk_write_queue, "data");

namespace {

constexpr uint32_t block_length  = 1 << 14;
constexpr uint32_t file_length   = 1 << 19;
constexpr uint32_t padding       = 1 << 12;
constexpr uint32_t chunk_length  = 2 * file_length + padding;
constexpr uint32_t block_count   = chunk_length / block_length;

constexpr int      prot_rw       = torrent::MemoryChunk::prot_read | torrent::MemoryChunk::prot_write;

// The padding attribute is set while the torrent is loaded.
class test_file : public torrent::File {
public:
  explicit test_file(bool is_padding) {
    if (is_padding) {
      set_flags_protected(flag_attr_padding);
      return;
    }

    int fd = ::memfd_create("libtorrent_test", MFD_CLOEXEC);

    CPPUNIT_ASSERT(fd != -1 && ::ftruncate(fd, file_length) == 0);

    set_file_descriptor(fd);
    set_protection(prot_rw);
  }
};

torrent::MemoryChunk
map_memory(int fd, uint32_t length) {
  auto* ptr = static_cast<char*>(::mmap(nullptr, length, PROT_READ | PROT_WRITE, fd == -1 ? MAP_ANON | MAP_PRIVATE : MAP_SHARED, fd, 0));

  CPPUNIT_ASSERT(ptr != MAP_FAILED);
  return {ptr, ptr, ptr + length, prot_rw};
}

} // namespace

void
test_chunk_write_queue::setUp() {
  TestFixtureWithMainThread::setUp();

  for (bool is_padding : {false, true, false})
    m_files.push_back(std::make_unique<test_file>(is_padding));

  m_chunk_manager = std::make_unique<torrent::ChunkManager>();
  m_chunk_list    = std::make_unique<torrent::ChunkList>();
  m_write_queue   = std::make_unique<torrent::ChunkWriteQueue>();

  m_chunk_list->set_manager(m_chunk_manager.get());
  m_chunk_list->slot_create_chunk()    = [this](auto, auto) { return create_chunk(); };
  m_chunk_list->slot_free_diskspace()  = [](auto&) { return 0; };
  m_chunk_list->slot_storage_error()   = [this](const auto& message) { m_errors.push_back(message); };
  m_chunk_list->set_chunk_size(chunk_length);
  m_chunk_list->resize(1);

  m_handle = m_chunk_list->get(0, torrent::ChunkList::get_not_hashing | torrent::ChunkList::get_writable);
}

void
test_chunk_write_queue::tearDown() {
  m_write_queue->remove(m_chunk_list.get());
  m_write_queue.reset();

  m_chunk_list->release(&m_handle, torrent::ChunkList::release_default);
  m_chunk_list.reset();
  m_chunk_manager.reset();

  for (auto& file : m_files) {
    if (file->is_open())
      ::close(file->file_descriptor());

    file->reset_file_descriptor();
  }

  m_files.clear();
  m_errors.clear();

  TestFixtureWithMainThread::tearDown();
}

torrent::Chunk*
test_chunk_write_queue::create_chunk() {
  auto* chunk = new torrent::Chunk;

  for (auto& file : m_files) {
    chunk->push_back(torrent::ChunkPart::MAPPED_MMAP, map_memory(file->file_descriptor(), file->is_padding() ? padding : file_length));
    chunk->back().set_file(file.get(), 0);
  }

  return chunk;
}

std::string
test_chunk_write_queue::file_contents() const {
  std::string contents(2 * file_length, '\0');

  CPPUNIT_ASSERT(::pread(m_files.front()->file_descriptor(), contents.data(), file_length, 0) == file_length);
  CPPUNIT_ASSERT(::pread(m_files.back()->file_descriptor(), contents.data() + file_length, file_length, 0) == file_length);

  return contents;
}

void
test_chunk_write_queue::push_block(uint32_t offset, char fill) {
  auto data = std::make_unique<char[]>(block_length);
  std::memset(data.get(), fill, block_length);

  CPPUNIT_ASSERT(m_write_queue->push(m_chunk_list.get(), m_handle, offset, data, block_length));
  CPPUNIT_ASSERT(data == nullptr);
}

void
test_chunk_write_queue::push_all_blocks() {
  for (uint32_t i = 0; i < block_count; i++)
    push_block(i * block_length, 'a' + i % 26);
}

// Blocks of a whole chunk are added much faster than the threads write them.
void
test_chunk_write_queue::fill_queue() {
  while (!m_write_queue->is_full()) {
    auto data = std::make_unique_for_overwrite<char[]>(chunk_length);

    CPPUNIT_ASSERT(m_write_queue->push(m_chunk_list.get(), m_handle, 0, data, chunk_length));
  }
}

// The queue gives its handle back once the main thread has seen that all the blocks are written.
bool
test_chunk_write_queue::is_chunk_released() const {
  return m_handle.object()->writable() == 1;
}

bool
test_chunk_write_queue::process_until(const std::function<bool()>& is_done) {
  return wait_for_true([&] {
      m_main_thread->test_process_events_without_cached_time();
      return is_done();
    });
}

void
test_chunk_write_queue::test_blocks_are_written() {
  std::string expected(chunk_length, '\0');

  for (uint32_t i = 0; i < block_count; i++)
    std::memset(expected.data() + i * block_length, 'a' + i % 26, block_length);

  expected.erase(file_length, padding);

  push_all_blocks();

  CPPUNIT_ASSERT(!is_chunk_released());
  CPPUNIT_ASSERT(process_until([this] { return is_chunk_released(); }));

  CPPUNIT_ASSERT(m_write_queue->bytes() == 0);
  CPPUNIT_ASSERT(file_contents() == expected);
  CPPUNIT_ASSERT(m_errors.empty());
}

// The slot is called when the last block is in the file, not before.
void
test_chunk_write_queue::test_call_when_written() {
  std::string contents;

  CPPUNIT_ASSERT(!m_write_queue->call_when_written(m_handle.object(), [] {}));

  push_all_blocks();

  CPPUNIT_ASSERT(m_write_queue->call_when_written(m_handle.object(), [&] { contents = file_contents(); }));
  CPPUNIT_ASSERT(process_until([this] { return is_chunk_released(); }));

  // The blocks leave out the end of the chunk, as long as the padding.
  CPPUNIT_ASSERT(contents.size() == 2 * file_length);
  CPPUNIT_ASSERT(contents.find('\0') == 2 * file_length - padding);
  CPPUNIT_ASSERT(!m_write_queue->call_when_written(m_handle.object(), [] {}));
}

void
test_chunk_write_queue::test_full_queue_resumes_readers() {
  int resumed = 0;
  int removed = 0;

  fill_queue();

  m_write_queue->add_reader(&resumed, [&] { resumed++; });
  m_write_queue->add_reader(&removed, [&] { removed++; });
  m_write_queue->remove_reader(&removed);

  CPPUNIT_ASSERT(process_until([this] { return is_chunk_released(); }));

  CPPUNIT_ASSERT(resumed == 1);
  CPPUNIT_ASSERT(removed == 0);
}

void
test_chunk_write_queue::test_remove_drops_blocks() {
  int resumed = 0;
  int written = 0;

  fill_queue();

  m_write_queue->add_reader(&resumed, [&] { resumed++; });
  m_write_queue->call_when_written(m_handle.object(), [&] { written++; });
  m_write_queue->remove(m_chunk_list.get());

  CPPUNIT_ASSERT(m_write_queue->bytes() == 0);
  CPPUNIT_ASSERT(is_chunk_released());
  CPPUNIT_ASSERT(resumed == 1);

  // Nothing is written after this, even by a thread that had already taken a block.
  CPPUNIT_ASSERT(::ftruncate(m_files.front()->file_descriptor(), 0) == 0);
  CPPUNIT_ASSERT(::ftruncate(m_files.front()->file_descriptor(), file_length) == 0);

  push_block(0, 'b');
  CPPUNIT_ASSERT(process_until([this] { return is_chunk_released(); }));

  auto contents = file_contents();

  CPPUNIT_ASSERT(contents[0] == 'b');
  CPPUNIT_ASSERT(contents.find_first_not_of('\0', block_length) >= file_length);
  CPPUNIT_ASSERT(written == 0);
  CPPUNIT_ASSERT(m_errors.empty());
}

void
test_chunk_write_queue::test_write_error_is_reported() {
  // Writing to a descriptor that is only open for reading fails.
  std::string path = "/proc/self/fd/" + std::to_string(m_files.front()->file_descriptor());
  int         fd   = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);

  CPPUNIT_ASSERT(fd != -1 && ::dup2(fd, m_files.front()->file_descriptor()) != -1);
  ::close(fd);

  int written = 0;

  push_block(0, 'a');
  push_block(block_length, 'b');
  m_write_queue->call_when_written(m_handle.object(), [&] { written++; });

  CPPUNIT_ASSERT(process_until([this] { return !m_errors.empty(); }));

  CPPUNIT_ASSERT(m_errors.front() == "Could not write a block: " + std::string(std::strerror(EBADF)));
  CPPUNIT_ASSERT(is_chunk_released());
  CPPUNIT_ASSERT(m_write_queue->bytes() == 0);

  // The rest of the blocks was dropped, so there is only one error and nothing to hash.
  m_main_thread->test_process_events_without_cached_time();

  CPPUNIT_ASSERT(m_errors.size() == 1);
  CPPUNIT_ASSERT(written == 0);
}

void
test_chunk_write_queue::test_other_file_system_is_refused() {
  int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);

  CPPUNIT_ASSERT(fd != -1 && ::dup2(fd, m_files.back()->file_descriptor()) != -1);
  ::close(fd);

  // The block is in both files, and only the second one is refused.
  auto data = std::make_unique<char[]>(block_length);

  CPPUNIT_ASSERT(!m_write_queue->push(m_chunk_list.get(), m_handle, file_length - padding, data, block_length));
  CPPUNIT_ASSERT(data != nullptr);
  CPPUNIT_ASSERT(m_write_queue->bytes() == 0);
  CPPUNIT_ASSERT(is_chunk_released());
}

#endif // __linux__

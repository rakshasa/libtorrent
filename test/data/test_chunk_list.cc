#include "config.h"

#include "test_chunk_list.h"

#include "data/chunk_manager.h"
#include "torrent/exceptions.h"
#include "torrent/runtime/memory_manager.h"
#include "torrent/runtime/runtime.h"

CPPUNIT_TEST_SUITE_NAMED_REGISTRATION(test_chunk_list, "data");

torrent::Chunk*
func_create_chunk(uint32_t index, [[maybe_unused]] int prot_flags) {
  // Do proper handling of prot_flags...
  char* memory_part1 = (char*)mmap(NULL, 10, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);

  if (memory_part1 == MAP_FAILED)
    throw torrent::internal_error("func_create_chunk() failed: " + std::string(strerror(errno)));

  std::memset(memory_part1, index, 10);

  torrent::Chunk* chunk = new torrent::Chunk();
  chunk->push_back(torrent::ChunkPart::MAPPED_MMAP, torrent::MemoryChunk(memory_part1, memory_part1, memory_part1 + 10, torrent::MemoryChunk::prot_read));

  if (chunk == NULL)
    throw torrent::internal_error("func_create_chunk() failed: chunk == NULL.");

  return chunk;
}

uint64_t
func_free_diskspace([[maybe_unused]] torrent::ChunkList* chunk_list) {
  return 0;
}

void
func_storage_error([[maybe_unused]] torrent::ChunkList* chunk_list, [[maybe_unused]] const std::string& message) {
}

void
test_chunk_list::test_basic() {
  torrent::ChunkManager chunk_manager;
  torrent::ChunkList chunk_list;

  CPPUNIT_ASSERT(chunk_list.flags() == 0);
  CPPUNIT_ASSERT(chunk_list.chunk_size() == 0);

  chunk_list.set_chunk_size(1 << 16);
  chunk_list.set_manager(&chunk_manager);
  chunk_list.resize(32);

  CPPUNIT_ASSERT(chunk_list.size() == 32);
  CPPUNIT_ASSERT(chunk_list.chunk_size() == (1 << 16));

  for (unsigned int i = 0; i < 32; i++)
    CPPUNIT_ASSERT(chunk_list[i].index() == i);
}

void
test_chunk_list::test_get_release() {
  SETUP_CHUNK_LIST();

  CPPUNIT_ASSERT(!(*chunk_list)[0].is_valid());

  torrent::ChunkHandle handle_0 = chunk_list->get(0, torrent::ChunkList::get_not_hashing);

  CPPUNIT_ASSERT(handle_0.object() != NULL);
  CPPUNIT_ASSERT(handle_0.object()->index() == 0);
  CPPUNIT_ASSERT(handle_0.index() == 0);
  CPPUNIT_ASSERT(!handle_0.is_writable());
  CPPUNIT_ASSERT(!handle_0.is_blocking());

  CPPUNIT_ASSERT((*chunk_list)[0].is_valid());
  CPPUNIT_ASSERT((*chunk_list)[0].references() == 1);
  CPPUNIT_ASSERT((*chunk_list)[0].writable() == 0);
  CPPUNIT_ASSERT((*chunk_list)[0].blocking() == 0);

  chunk_list->release(&handle_0, torrent::ChunkList::release_default);

  torrent::ChunkHandle handle_1 = chunk_list->get(1, torrent::ChunkList::get_not_hashing | torrent::ChunkList::get_writable);

  CPPUNIT_ASSERT(handle_1.object() != NULL);
  CPPUNIT_ASSERT(handle_1.object()->index() == 1);
  CPPUNIT_ASSERT(handle_1.index() == 1);
  CPPUNIT_ASSERT(handle_1.is_writable());
  CPPUNIT_ASSERT(!handle_1.is_blocking());

  CPPUNIT_ASSERT((*chunk_list)[1].is_valid());
  CPPUNIT_ASSERT((*chunk_list)[1].references() == 1);
  CPPUNIT_ASSERT((*chunk_list)[1].writable() == 1);
  CPPUNIT_ASSERT((*chunk_list)[1].blocking() == 0);

  chunk_list->release(&handle_1, torrent::ChunkList::release_default);

  torrent::ChunkHandle handle_2 = chunk_list->get(2, torrent::ChunkList::get_not_hashing | torrent::ChunkList::get_blocking);

  CPPUNIT_ASSERT(handle_2.object() != NULL);
  CPPUNIT_ASSERT(handle_2.object()->index() == 2);
  CPPUNIT_ASSERT(handle_2.index() == 2);
  CPPUNIT_ASSERT(!handle_2.is_writable());
  CPPUNIT_ASSERT(handle_2.is_blocking());

  CPPUNIT_ASSERT((*chunk_list)[2].is_valid());
  CPPUNIT_ASSERT((*chunk_list)[2].references() == 1);
  CPPUNIT_ASSERT((*chunk_list)[2].writable() == 0);
  CPPUNIT_ASSERT((*chunk_list)[2].blocking() == 1);

  chunk_list->release(&handle_2, torrent::ChunkList::release_default);

  // Test ro->wr, etc.

  CLEANUP_CHUNK_LIST();
}

// Make sure we can't go into writable when blocking, etc.
void
test_chunk_list::test_blocking() {
  SETUP_CHUNK_LIST();

  torrent::ChunkHandle handle_0_ro = chunk_list->get(0, torrent::ChunkList::get_not_hashing | torrent::ChunkList::get_blocking);
  CPPUNIT_ASSERT(handle_0_ro.is_valid());

  // Test writable, etc, on blocking without get_nonblock using a
  // timer on other thread.
  // torrent::ChunkHandle handle_1 = chunk_list->get(0, torrent::ChunkList::get_writable);

  torrent::ChunkHandle handle_0_rw = chunk_list->get(0, torrent::ChunkList::get_not_hashing | torrent::ChunkList::get_writable | torrent::ChunkList::get_nonblock);

  CPPUNIT_ASSERT(!handle_0_rw.is_valid());
  CPPUNIT_ASSERT(handle_0_rw.error_number() == EAGAIN);

  chunk_list->release(&handle_0_ro, torrent::ChunkList::release_default);

  handle_0_rw = chunk_list->get(0, torrent::ChunkList::get_not_hashing | torrent::ChunkList::get_writable);
  CPPUNIT_ASSERT(handle_0_rw.is_valid());

  chunk_list->release(&handle_0_rw, torrent::ChunkList::release_default);

  CLEANUP_CHUNK_LIST();
}

// A valid chunk that does not contain the address must not hide the
// chunk that follows it.
void
test_chunk_list::test_find_address() {
  SETUP_CHUNK_LIST();

  torrent::ChunkHandle handle_0 = chunk_list->get(0, torrent::ChunkList::get_not_hashing);
  torrent::ChunkHandle handle_1 = chunk_list->get(1, torrent::ChunkList::get_not_hashing);

  CPPUNIT_ASSERT(handle_0.is_valid());
  CPPUNIT_ASSERT(handle_1.is_valid());

  char* address = (*chunk_list)[1].chunk()->front().chunk().begin();

  auto result = chunk_list->find_address(address);

  CPPUNIT_ASSERT(result.first != chunk_list->end());
  CPPUNIT_ASSERT(result.first->index() == 1);

  chunk_list->release(&handle_0, torrent::ChunkList::release_default);
  chunk_list->release(&handle_1, torrent::ChunkList::release_default);

  CLEANUP_CHUNK_LIST();
}

// TODO: Add tests for get_hashing, etc.

// Writes three times the chunks that fit in the memory limit within the same second. Every one must
// get its memory, as those written before it only wait to be synced.
static void
write_past_memory_limit(unsigned int chunks_in_use) {
  auto memory_manager = torrent::runtime::memory_manager();
  auto old_limit      = memory_manager->max_memory_usage();

  memory_manager->set_max_memory_usage(uint64_t{512} << 20);

  SETUP_CHUNK_LIST();

  chunk_list->clear();
  chunk_list->set_chunk_size(16 << 20);
  chunk_list->resize(96);
  chunk_list->slot_free_diskspace() = [](auto&) { return uint64_t{1} << 40; };
  chunk_manager->insert(chunk_list);

  std::vector<torrent::ChunkHandle> in_use;

  for (unsigned int i = 0; i < 96; i++) {
    auto handle = chunk_list->get(i, torrent::ChunkList::get_not_hashing | torrent::ChunkList::get_writable);

    CPPUNIT_ASSERT_MESSAGE("no memory for chunk " + std::to_string(i), handle.is_valid());

    if (in_use.size() < chunks_in_use)
      in_use.push_back(handle);
    else
      chunk_list->release(&handle, torrent::ChunkList::release_default);
  }

  for (auto& handle : in_use)
    chunk_list->release(&handle, torrent::ChunkList::release_default);

  chunk_list->clear();
  chunk_manager->erase(chunk_list);

  CLEANUP_CHUNK_LIST();

  memory_manager->set_max_memory_usage(old_limit);
}

void
test_chunk_list::test_memory_limit() {
  write_past_memory_limit(0);
}

// With 20 of the 32 chunks that fit in use, no try can free the quarter of the limit it asks for.
void
test_chunk_list::test_memory_limit_chunks_in_use() {
  write_past_memory_limit(20);
}

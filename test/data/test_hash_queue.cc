#include "config.h"

#include "test_hash_queue.h"

#include <functional>

#include "data/chunk_manager.h"
#include "data/hash_queue.h"
#include "data/hash_queue_node.h"
#include "torrent/exceptions.h"
#include "torrent/types/hash_view.h"
#include "torrent/types/sha1_hash.h"
#include "data/thread_disk.h"

#include "test_chunk_list.h"
#include "test_hash_check_queue.h"
#include "helpers/test_thread.h"
#include "helpers/test_utils.h"

CPPUNIT_TEST_SUITE_NAMED_REGISTRATION(test_hash_queue, "data");

using done_chunks_type = std::map<int, torrent::sha1_hash>;

namespace {
void
chunk_done(torrent::ChunkList* chunk_list, done_chunks_type* done_chunks, torrent::ChunkHandle handle, torrent::hash_view hash_value) {
  if (!hash_value.empty())
    (*done_chunks)[handle.index()] = *hash_value.cast_to_sha1_or_throw();

  chunk_list->release(&handle, torrent::ChunkList::release_default);
}

bool
check_for_chunk_done(torrent::HashQueue* hash_queue, done_chunks_type* done_chunks, int index) {
  hash_queue->work();
  return done_chunks->find(index) != done_chunks->end();
}

} // namespace

#define SETUP_HASH_QUEUE()                                              \
  done_chunks_type done_chunks;                                         \
  auto hash_queue = std::make_unique<torrent::HashQueue>();             \
                                                                        \
  torrent::ThreadDisk::thread_disk()->hash_check_queue()->slot_chunk_done() = [&](auto hc, const auto& hv) { \
      hash_queue->chunk_done(hc, hv);                                   \
    };

void
test_hash_queue::test_hash_view() {
  using torrent::hash_view;

  auto        sha1   = torrent::sha1_hash::new_zero();
  auto        other  = torrent::sha1_hash::new_zero();
  std::string sha256(32, '\0');
  sha256.back() = 'x';
  other[19]     = 'x';

  auto short_hash = std::string_view(sha256).substr(0, 19);
  auto long_hash  = hash_view::from_view_or_throw(sha256);
  auto digest     = hash_view::from_data_or_throw(sha1.data(), sha1.size());

  CPPUNIT_ASSERT(hash_view().empty());
  CPPUNIT_ASSERT(digest == hash_view::from_data_no_check(sha1.data(), sha1.size()));
  CPPUNIT_ASSERT(!(digest == hash_view()));
  CPPUNIT_ASSERT(!(digest == long_hash));
  CPPUNIT_ASSERT(digest == sha1);
  CPPUNIT_ASSERT(sha1 == digest);
  CPPUNIT_ASSERT(digest != other);
  CPPUNIT_ASSERT(hash_view() != sha1);
  CPPUNIT_ASSERT(long_hash != sha1);
  CPPUNIT_ASSERT(!hash_view().is_sha1());
  CPPUNIT_ASSERT_THROW(hash_view().cast_to_sha1_or_throw(), torrent::input_error);
  CPPUNIT_ASSERT(hash_view(sha1).view() == sha1.str());
  CPPUNIT_ASSERT(digest.is_sha1_or_throw());
  CPPUNIT_ASSERT(digest.cast_to_sha1_or_throw() == &sha1);
  CPPUNIT_ASSERT(hash_view::from_view_no_check(digest.view()).cast_to_sha1_no_check() == &sha1);
  CPPUNIT_ASSERT(hash_view::from_data_no_check(sha1.data(), sha1.size()).is_sha1());
  CPPUNIT_ASSERT(long_hash.view().data() == sha256.data());
  CPPUNIT_ASSERT(!long_hash.is_sha1());
  CPPUNIT_ASSERT_THROW(long_hash.cast_to_sha1_or_throw(), torrent::input_error);
  CPPUNIT_ASSERT_THROW(hash_view::from_view_or_throw(short_hash), torrent::input_error);
  CPPUNIT_ASSERT_THROW(hash_view::from_data_or_throw(nullptr, 20), torrent::input_error);
  CPPUNIT_ASSERT_THROW(hash_view::from_data_or_throw(sha256.data(), 31), torrent::input_error);
  CPPUNIT_ASSERT(torrent::sha1_hash::cast_from_data_or_throw(sha1.data(), sha1.size()) == &sha1);
  CPPUNIT_ASSERT_THROW(torrent::sha1_hash::cast_from_view_or_throw(short_hash), std::invalid_argument);
  CPPUNIT_ASSERT_THROW(torrent::sha1_hash::cast_from_view_or_throw(sha256), std::invalid_argument);
}

void
test_hash_queue::test_single() {
  SETUP_CHUNK_LIST();
  SETUP_HASH_QUEUE();

  torrent::ChunkHandle handle_0 = chunk_list->get(0, torrent::ChunkList::get_not_hashing | torrent::ChunkList::get_blocking);
  hash_queue->push_back(handle_0, NULL, std::bind(&chunk_done, chunk_list, &done_chunks, std::placeholders::_1, std::placeholders::_2));

  CPPUNIT_ASSERT(hash_queue->size() == 1);
  CPPUNIT_ASSERT(hash_queue->front().handle().is_blocking());
  CPPUNIT_ASSERT(hash_queue->front().handle().object() == &((*chunk_list)[0]));

  hash_queue->work();

  CPPUNIT_ASSERT(wait_for_true(std::bind(&check_for_chunk_done, hash_queue.get(), &done_chunks, 0)));
  CPPUNIT_ASSERT(done_chunks[0] == hash_for_index(0));

  // chunk_list->release(&handle_0);

  CPPUNIT_ASSERT(torrent::ThreadDisk::thread_disk()->hash_check_queue()->empty());
  hash_queue.reset();

  CLEANUP_CHUNK_LIST();
}

void
test_hash_queue::test_multiple() {
  SETUP_CHUNK_LIST();
  SETUP_HASH_QUEUE();

  for (unsigned int i = 0; i < 20; i++) {
    hash_queue->push_back(chunk_list->get(i, torrent::ChunkList::get_not_hashing | torrent::ChunkList::get_blocking),
                          NULL, std::bind(&chunk_done, chunk_list, &done_chunks, std::placeholders::_1, std::placeholders::_2));

    CPPUNIT_ASSERT(hash_queue->size() == i + 1);
    CPPUNIT_ASSERT(hash_queue->back().handle().is_blocking());
    CPPUNIT_ASSERT(hash_queue->back().handle().object() == &((*chunk_list)[i]));
  }

  for (unsigned int i = 0; i < 20; i++) {
    CPPUNIT_ASSERT(wait_for_true(std::bind(&check_for_chunk_done, hash_queue.get(), &done_chunks, i)));
    CPPUNIT_ASSERT(done_chunks[i] == hash_for_index(i));
  }

  CPPUNIT_ASSERT(torrent::ThreadDisk::thread_disk()->hash_check_queue()->empty());
  hash_queue.reset();

  CLEANUP_CHUNK_LIST();
}

void
test_hash_queue::test_erase() {
  SETUP_CHUNK_LIST();
  SETUP_HASH_QUEUE();

  for (unsigned int i = 0; i < 20; i++) {
    hash_queue->push_back(chunk_list->get(i, torrent::ChunkList::get_not_hashing | torrent::ChunkList::get_blocking),
                          NULL, std::bind(&chunk_done, chunk_list, &done_chunks, std::placeholders::_1, std::placeholders::_2));

    CPPUNIT_ASSERT(hash_queue->size() == i + 1);
  }

  hash_queue->remove(NULL);
  CPPUNIT_ASSERT(hash_queue->empty());

  CPPUNIT_ASSERT(torrent::ThreadDisk::thread_disk()->hash_check_queue()->empty());
  hash_queue.reset();

  CLEANUP_CHUNK_LIST();
}

void
test_hash_queue::test_erase_stress() {
  SETUP_CHUNK_LIST();
  SETUP_HASH_QUEUE();

  for (unsigned int i = 0; i < 1000; i++) {
    for (unsigned int i = 0; i < 20; i++) {
      hash_queue->push_back(chunk_list->get(i, torrent::ChunkList::get_not_hashing | torrent::ChunkList::get_blocking),
                            NULL, std::bind(&chunk_done, chunk_list, &done_chunks, std::placeholders::_1, std::placeholders::_2));

      CPPUNIT_ASSERT(hash_queue->size() == i + 1);
    }

    hash_queue->remove(NULL);
    CPPUNIT_ASSERT(hash_queue->empty());
  }

  CPPUNIT_ASSERT(torrent::ThreadDisk::thread_disk()->hash_check_queue()->empty());
  hash_queue.reset();

  CLEANUP_CHUNK_LIST();
}

// Test erase of different id's.

// Current code doesn't work well if we remove a hash...

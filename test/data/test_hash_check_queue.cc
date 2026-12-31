#include "config.h"

#include "test_hash_check_queue.h"

#include "helpers/test_thread.h"
#include "helpers/test_utils.h"

#include <functional>
#include <csignal>

#include "data/chunk_handle.h"
#include "data/chunk_manager.h"
#include "data/thread_disk.h"
#include "utils/sha1.h"
#include "torrent/exceptions.h"
#include "torrent/system/callbacks.h"
#include "torrent/utils/string_manip.h"

#include "test_chunk_list.h"

CPPUNIT_TEST_SUITE_NAMED_REGISTRATION(test_hash_check_queue, "data");

namespace {
pthread_mutex_t done_chunks_lock = PTHREAD_MUTEX_INITIALIZER;

void
chunk_done(done_chunks_type* done_chunks, torrent::HashChunk* hash_chunk, const std::string& hash_value) {
  pthread_mutex_lock(&done_chunks_lock);
  (*done_chunks)[hash_chunk->handle().index()] = hash_value;
  pthread_mutex_unlock(&done_chunks_lock);
}
} // namespace

std::string
hash_for_index(uint32_t index) {
  char buffer[10];
  std::memset(buffer, index, 10);

  torrent::Sha1 sha1;
  std::string hash(20, '\0');
  sha1.init();
  sha1.update(buffer, 10);
  sha1.final_c(hash.data());

  return hash;
}

bool
verify_hash(const done_chunks_type* done_chunks, int index, const std::string& hash) {
  pthread_mutex_lock(&done_chunks_lock);
  done_chunks_type::const_iterator itr = done_chunks->find(index);

  if (itr == done_chunks->end()) {
    pthread_mutex_unlock(&done_chunks_lock);
    return false;
  }

  bool matches = itr->second == hash;
  pthread_mutex_unlock(&done_chunks_lock);

  if (!matches) {
    // std::cout << "chunk compare: " << index << " "
    //           << torrent::hash_string_to_hex_str(itr->second) << ' ' << torrent::hash_string_to_hex_str(hash) << ' '
    //           << (itr != done_chunks->end() && itr->second == hash)
    //           << std::endl;
    throw torrent::internal_error("Could not verify hash...");
  }

  return true;
}

void
test_hash_check_queue::test_single() {
  SETUP_CHUNK_LIST();
  torrent::HashCheckQueue hash_queue;

  done_chunks_type done_chunks;
  hash_queue.slot_chunk_done() = std::bind(&chunk_done, &done_chunks, std::placeholders::_1, std::placeholders::_2);

  torrent::ChunkHandle handle_0 = chunk_list->get(0, torrent::ChunkList::get_not_hashing | torrent::ChunkList::get_blocking);

  hash_queue.push_back(new torrent::HashChunk(handle_0));

  // TODO: Add a way to freeze disk_thread so we can verify the state of the queue.

  // CPPUNIT_ASSERT(hash_queue.size() == 1);
  // CPPUNIT_ASSERT(hash_queue.front()->handle().is_blocking());
  // CPPUNIT_ASSERT(hash_queue.front()->handle().object() == &((*chunk_list)[0]));

  torrent::disk_thread::callback([&hash_queue] { hash_queue.perform(); });

  CPPUNIT_ASSERT(wait_for_true([&done_chunks] { return verify_hash(&done_chunks, 0, hash_for_index(0)); }));

  // Should not be needed... Also verify that HashChunk gets deleted.
  chunk_list->release(&handle_0, torrent::ChunkList::release_default);

  CLEANUP_CHUNK_LIST();
}

void
test_hash_check_queue::test_merkle() {
  SETUP_CHUNK_LIST();
  torrent::HashCheckQueue hash_queue;

  done_chunks_type done_chunks;
  hash_queue.slot_chunk_done() = std::bind(&chunk_done, &done_chunks, std::placeholders::_1, std::placeholders::_2);

  torrent::ChunkHandle handle = chunk_list->get(3, torrent::ChunkList::get_not_hashing | torrent::ChunkList::get_blocking);

  hash_queue.push_back(new torrent::HashChunk(handle, torrent::MerkleHash(2)));
  torrent::disk_thread::callback([&hash_queue] { hash_queue.perform(); });

  // The chunk is one short block of a tree with four.
  std::string root(32, '\0');
  torrent::utils::transform_from_hex(std::string("b6346b7e06431c60ac57ed02ac6f601fb6550667bac93e33314720dab3aa9415"), root);

  CPPUNIT_ASSERT(wait_for_true([&] { return verify_hash(&done_chunks, 3, root); }));

  chunk_list->release(&handle, torrent::ChunkList::release_default);

  CLEANUP_CHUNK_LIST();
}

void
test_hash_check_queue::test_sha256() {
  SETUP_CHUNK_LIST();
  torrent::HashCheckQueue hash_queue;

  done_chunks_type done_chunks;
  hash_queue.slot_chunk_done() = std::bind(&chunk_done, &done_chunks, std::placeholders::_1, std::placeholders::_2);

  torrent::ChunkHandle handle = chunk_list->get(3, torrent::ChunkList::get_not_hashing | torrent::ChunkList::get_blocking);

  hash_queue.push_back(new torrent::HashChunk(handle, torrent::Sha256()));
  torrent::disk_thread::callback([&hash_queue] { hash_queue.perform(); });

  std::string hash(32, '\0');
  torrent::utils::transform_from_hex(std::string("dbda5da465810478f5f61b03c8744106cbffe08605d30b5eb695470c087897d8"), hash);

  CPPUNIT_ASSERT(wait_for_true([&] { return verify_hash(&done_chunks, 3, hash); }));

  chunk_list->release(&handle, torrent::ChunkList::release_default);

  CLEANUP_CHUNK_LIST();
}

void
test_hash_check_queue::test_multiple() {
  SETUP_CHUNK_LIST();
  torrent::HashCheckQueue hash_queue;

  done_chunks_type done_chunks;
  hash_queue.slot_chunk_done() = std::bind(&chunk_done, &done_chunks, std::placeholders::_1, std::placeholders::_2);

  handle_list handles;

  for (unsigned int i = 0; i < 20; i++) {
    handles.push_back(chunk_list->get(i, torrent::ChunkList::get_not_hashing | torrent::ChunkList::get_blocking));

    hash_queue.push_back(new torrent::HashChunk(handles.back()));

    // CPPUNIT_ASSERT(hash_queue.size() == i + 1);
    // CPPUNIT_ASSERT(hash_queue.back()->handle().is_blocking());
    // CPPUNIT_ASSERT(hash_queue.back()->handle().object() == &((*chunk_list)[i]));
  }

  torrent::disk_thread::callback([&hash_queue] { hash_queue.perform(); });

  CPPUNIT_ASSERT(wait_for_true([&done_chunks] {
    for (unsigned int i = 0; i < 20; i++) {
      if (!verify_hash(&done_chunks, i, hash_for_index(i)))
        return false;
    }

    return true;
  }));

  for (unsigned int i = 0; i < 20; i++)
    chunk_list->release(&handles[i], torrent::ChunkList::release_default);

  CLEANUP_CHUNK_LIST();
}

void
test_hash_check_queue::test_erase() {
  // SETUP_CHUNK_LIST();
  // torrent::HashCheckQueue hash_queue;

  // done_chunks_type done_chunks;
  // hash_queue.slot_chunk_done() = std::bind(&chunk_done, &done_chunks, std::placeholders::_1, std::placeholders::_2);

  // handle_list handles;

  // for (unsigned int i = 0; i < 20; i++) {
  //   handles.push_back(chunk_list->get(i, torrent::ChunkList::get_not_hashing | torrent::ChunkList::get_blocking));

  //   hash_queue.push_back(new torrent::HashChunk(handles.back()));

  //   CPPUNIT_ASSERT(hash_queue.size() == i + 1);
  //   CPPUNIT_ASSERT(hash_queue.back()->handle().is_blocking());
  //   CPPUNIT_ASSERT(hash_queue.back()->handle().object() == &((*chunk_list)[i]));
  // }

  // hash_queue.perform();

  // for (unsigned int i = 0; i < 20; i++) {
  //   CPPUNIT_ASSERT(done_chunks.find(i) != done_chunks.end());
  //   CPPUNIT_ASSERT(done_chunks[i] == hash_for_index(i));

  //   // Should not be needed...
  //   chunk_list->release(&handles[i]);
  // }

  // CLEANUP_CHUNK_LIST();
}

void
test_hash_check_queue::test_thread_interrupt() {
  SETUP_CHUNK_LIST();

  torrent::HashCheckQueue* hash_queue = torrent::ThreadDisk::thread_disk()->hash_check_queue();

  done_chunks_type done_chunks;
  hash_queue->slot_chunk_done() = std::bind(&chunk_done, &done_chunks, std::placeholders::_1, std::placeholders::_2);

  for (int i = 0; i < 1000; i++) {
    pthread_mutex_lock(&done_chunks_lock);
    done_chunks.erase(0);
    pthread_mutex_unlock(&done_chunks_lock);

    torrent::ChunkHandle handle_0 = chunk_list->get(0, torrent::ChunkList::get_not_hashing | torrent::ChunkList::get_blocking);

    hash_queue->push_back(new torrent::HashChunk(handle_0));
    torrent::disk_thread::thread()->interrupt();

    CPPUNIT_ASSERT(wait_for_true(std::bind(&verify_hash, &done_chunks, 0, hash_for_index(0))));
    chunk_list->release(&handle_0, torrent::ChunkList::release_default);
  }

  CLEANUP_CHUNK_LIST();
}

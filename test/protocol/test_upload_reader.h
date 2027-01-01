#include <atomic>
#include <memory>
#include <vector>

#include "data/chunk_list.h"
#include "data/chunk_manager.h"
#include "protocol/upload_reader.h"
#include "test/helpers/test_main_thread.h"
#include "torrent/system/thread_pool.h"

class TestUploadReader : public TestFixtureWithMainThread {
  CPPUNIT_TEST_SUITE(TestUploadReader);

  CPPUNIT_TEST(test_waits_for_block_not_in_memory);
  CPPUNIT_TEST(test_block_in_memory_is_ready_at_once);
  CPPUNIT_TEST(test_asking_again_does_not_read_again);
  CPPUNIT_TEST(test_reads_more_than_requested);
  CPPUNIT_TEST(test_clear_while_reading);
  CPPUNIT_TEST(test_deleted_before_read_is_received);
  CPPUNIT_TEST(test_result_of_dropped_read);
  CPPUNIT_TEST(test_threads_stopped_when_next_block_is_ready);
  CPPUNIT_TEST(test_cleared_at_any_time);
  CPPUNIT_TEST(test_deleted_when_next_block_is_ready);
  CPPUNIT_TEST(test_cancelled_block_makes_way_for_next);
  CPPUNIT_TEST(test_cancelled_last_block_of_read);
  CPPUNIT_TEST(test_random_requests_and_cancels);
  CPPUNIT_TEST(test_next_read_starts_before_it_is_needed);
  CPPUNIT_TEST(test_requests_alternating_between_chunks);
  CPPUNIT_TEST(test_limits_what_is_read_ahead);
  CPPUNIT_TEST(test_keeps_memory_for_downloads);
  CPPUNIT_TEST(test_reads_dropped_block_again);
  CPPUNIT_TEST(test_invalid_block_is_left_to_the_sender);
  CPPUNIT_TEST(test_invalid_block_is_not_looked_for_in_an_old_read);

  CPPUNIT_TEST_SUITE_END();

public:
  void setUp() override;
  void tearDown() override;

  void test_waits_for_block_not_in_memory();
  void test_block_in_memory_is_ready_at_once();
  void test_asking_again_does_not_read_again();
  void test_reads_more_than_requested();
  void test_clear_while_reading();
  void test_deleted_before_read_is_received();
  void test_result_of_dropped_read();
  void test_threads_stopped_when_next_block_is_ready();
  void test_cleared_at_any_time();
  void test_deleted_when_next_block_is_ready();
  void test_cancelled_block_makes_way_for_next();
  void test_cancelled_last_block_of_read();
  void test_random_requests_and_cancels();
  void test_next_read_starts_before_it_is_needed();
  void test_requests_alternating_between_chunks();
  void test_limits_what_is_read_ahead();
  void test_keeps_memory_for_downloads();
  void test_reads_dropped_block_again();
  void test_invalid_block_is_left_to_the_sender();
  void test_invalid_block_is_not_looked_for_in_an_old_read();

private:
  void request_blocks(uint32_t chunk_index, uint32_t first_block, uint32_t block_count);

  bool is_next_block_ready();
  bool has_to_wait_for_next_block();
  void hold_threads();
  void release_threads();
  bool wait_until_next_block_is_ready();
  void send_next_block();

  bool is_chunk_mapped(uint32_t chunk_index);

  std::unique_ptr<torrent::ChunkManager>       m_chunk_manager;
  std::unique_ptr<torrent::ChunkList>          m_chunk_list;
  std::unique_ptr<torrent::system::ThreadPool> m_chunk_read_pool;
  std::unique_ptr<torrent::UploadReader>       m_upload_reader;

  torrent::UploadReader::request_queue_type    m_requested_blocks;
  int                                          m_next_block_ready_calls{};

  std::vector<std::shared_ptr<torrent::system::PoolTask>> m_blocking_tasks;

  std::atomic<int>                             m_held_threads{};
  std::atomic<bool>                            m_can_threads_return{};
};

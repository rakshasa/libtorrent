#ifndef TEST_DATA_CHUNK_WRITE_QUEUE_H
#define TEST_DATA_CHUNK_WRITE_QUEUE_H

#include <memory>
#include <string>
#include <vector>

#include "data/chunk_list.h"
#include "data/chunk_manager.h"
#include "data/chunk_write_queue.h"
#include "test/helpers/test_main_thread.h"
#include "torrent/data/file.h"

// One chunk that spans two files with padding in between.
class test_chunk_write_queue : public TestFixtureWithMainThread {
  CPPUNIT_TEST_SUITE(test_chunk_write_queue);

  CPPUNIT_TEST(test_blocks_are_written);
  CPPUNIT_TEST(test_wait_until_written);
  CPPUNIT_TEST(test_full_queue_resumes_readers);
  CPPUNIT_TEST(test_remove_drops_blocks);
  CPPUNIT_TEST(test_write_error_is_reported);
  CPPUNIT_TEST(test_other_file_system_is_refused);

  CPPUNIT_TEST_SUITE_END();

public:
  void setUp() override;
  void tearDown() override;

  void test_blocks_are_written();
  void test_wait_until_written();
  void test_full_queue_resumes_readers();
  void test_remove_drops_blocks();
  void test_write_error_is_reported();
  void test_other_file_system_is_refused();

private:
  torrent::Chunk*     create_chunk();
  std::string         file_contents() const;

  void                push_block(uint32_t offset, char fill);
  void                push_all_blocks();
  void                fill_queue();
  bool                is_chunk_released() const;
  bool                process_until(const std::function<bool()>& is_done);

  std::vector<std::unique_ptr<torrent::File>> m_files;
  std::vector<std::string>                    m_errors;

  std::unique_ptr<torrent::ChunkManager>      m_chunk_manager;
  std::unique_ptr<torrent::ChunkList>         m_chunk_list;
  std::unique_ptr<torrent::ChunkWriteQueue>   m_write_queue;

  torrent::ChunkHandle                        m_handle;
};

#endif

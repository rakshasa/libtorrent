#ifndef LIBTORRENT_TEST_PROTOCOL_TEST_WEB_SEED_LIST_H
#define LIBTORRENT_TEST_PROTOCOL_TEST_WEB_SEED_LIST_H

#include "test/helpers/test_fixture.h"

class test_web_seed_list : public test_fixture {
  CPPUNIT_TEST_SUITE(test_web_seed_list);

  CPPUNIT_TEST(test_url_list_of_torrent);
  CPPUNIT_TEST(test_request_url);
  CPPUNIT_TEST(test_find_longest_gap);
  CPPUNIT_TEST(test_downloads_all_files);
  CPPUNIT_TEST(test_downloads_through_throttle);
  CPPUNIT_TEST(test_leaves_the_blocks_of_peers);
  CPPUNIT_TEST(test_corrupt_data_disables);
  CPPUNIT_TEST(test_missing_file_is_skipped);
  CPPUNIT_TEST(test_failure_is_retried_later);
  CPPUNIT_TEST(test_stop_while_downloading);
  CPPUNIT_TEST(test_storage_error_while_downloading);

  CPPUNIT_TEST_SUITE_END();

public:
  void setUp() override;
  void tearDown() override;

  void test_url_list_of_torrent();
  void test_request_url();
  void test_find_longest_gap();
  void test_downloads_all_files();
  void test_downloads_through_throttle();
  void test_leaves_the_blocks_of_peers();
  void test_corrupt_data_disables();
  void test_missing_file_is_skipped();
  void test_failure_is_retried_later();
  void test_stop_while_downloading();
  void test_storage_error_while_downloading();
};

#endif

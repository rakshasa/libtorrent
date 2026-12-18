#include "helpers/test_fixture.h"

class test_torrent : public test_fixture {
  CPPUNIT_TEST_SUITE(test_torrent);
  CPPUNIT_TEST(test_cleanup_removes_downloads);
  CPPUNIT_TEST(test_download_lifetime);
  CPPUNIT_TEST(test_download_lifecycle_callbacks);
  CPPUNIT_TEST(test_download_internal_callbacks);
  CPPUNIT_TEST(test_download_close_cleanup);
  CPPUNIT_TEST(test_download_main_callbacks);
  CPPUNIT_TEST(test_download_tracker_callbacks_cleanup);
  CPPUNIT_TEST(test_download_open_hash_ranges);
  CPPUNIT_TEST(test_download_open_file_flags);
  CPPUNIT_TEST(test_download_tick_callbacks);
  CPPUNIT_TEST(test_download_tick_offsets);
  CPPUNIT_TEST(test_download_lifecycle_removal);
  CPPUNIT_TEST(test_download_start_stop_callbacks);
  CPPUNIT_TEST(test_download_start_stop_removal);
  CPPUNIT_TEST(test_download_initial_seeding);
  CPPUNIT_TEST(test_download_start_wanted_chunks);
  CPPUNIT_TEST(test_meta_download_trust_and_name);
  CPPUNIT_TEST(test_download_add_zero_info_hash);
  CPPUNIT_TEST(test_download_find_unknown_hash);
  CPPUNIT_TEST(test_download_find_wrong_size);
  CPPUNIT_TEST(test_download_handshake_lookup);
  CPPUNIT_TEST(test_download_handshake_count);
  CPPUNIT_TEST(test_download_incoming_handshake_count);
  CPPUNIT_TEST(test_runtime_download_manager);
  CPPUNIT_TEST(test_download_manager_order);
  CPPUNIT_TEST(test_scope_guard);
  CPPUNIT_TEST(test_resume_extra_tracker);
  CPPUNIT_TEST(test_resume_extra_tracker_unavailable);
  CPPUNIT_TEST(test_single_file_name_utf8);
  CPPUNIT_TEST_SUITE_END();

public:
  void setUp() override;
  void tearDown() override;

  void test_cleanup_removes_downloads();
  void test_download_lifetime();
  void test_download_lifecycle_callbacks();
  void test_download_internal_callbacks();
  void test_download_close_cleanup();
  void test_download_main_callbacks();
  void test_download_tracker_callbacks_cleanup();
  void test_download_open_hash_ranges();
  void test_download_open_file_flags();
  void test_download_tick_callbacks();
  void test_download_tick_offsets();
  void test_download_lifecycle_removal();
  void test_download_start_stop_callbacks();
  void test_download_start_stop_removal();
  void test_download_initial_seeding();
  void test_download_start_wanted_chunks();
  void test_meta_download_trust_and_name();
  void test_download_add_zero_info_hash();
  void test_download_find_unknown_hash();
  void test_download_find_wrong_size();
  void test_download_handshake_lookup();
  void test_download_handshake_count();
  void test_download_incoming_handshake_count();
  void test_runtime_download_manager();
  void test_download_manager_order();
  void test_scope_guard();
  void test_resume_extra_tracker();
  void test_resume_extra_tracker_unavailable();
  void test_single_file_name_utf8();
};

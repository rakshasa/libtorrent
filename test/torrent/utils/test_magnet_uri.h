#include "helpers/test_main_thread.h"

class test_magnet_uri : public TestFixtureWithMainThread {
  CPPUNIT_TEST_SUITE(test_magnet_uri);

  CPPUNIT_TEST(test_hex_info_hash);
  CPPUNIT_TEST(test_base32_info_hash);
  CPPUNIT_TEST(test_url_encoded_info_hash);
  CPPUNIT_TEST(test_skips_other_exact_topics);
  CPPUNIT_TEST(test_duplicate_trackers_are_kept);
  CPPUNIT_TEST(test_rejects_invalid_uris);

  CPPUNIT_TEST_SUITE_END();

public:
  void test_hex_info_hash();
  void test_base32_info_hash();
  void test_url_encoded_info_hash();
  void test_skips_other_exact_topics();
  void test_duplicate_trackers_are_kept();
  void test_rejects_invalid_uris();
};

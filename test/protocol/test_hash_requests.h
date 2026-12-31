#include "test/helpers/test_main_thread.h"

class test_hash_requests : public TestFixtureWithMainThread {
  CPPUNIT_TEST_SUITE(test_hash_requests);

  CPPUNIT_TEST(test_hashes);
  CPPUNIT_TEST(test_hashes_with_padding);
  CPPUNIT_TEST(test_hashes_not_available);
  CPPUNIT_TEST(test_answer);
  CPPUNIT_TEST(test_reject);
  CPPUNIT_TEST(test_partial_message);
  CPPUNIT_TEST(test_invalid_messages);
  CPPUNIT_TEST(test_too_many_requests);

  CPPUNIT_TEST_SUITE_END();

public:
  void setUp() override;
  void tearDown() override;

  void test_hashes();
  void test_hashes_with_padding();
  void test_hashes_not_available();
  void test_answer();
  void test_reject();
  void test_partial_message();
  void test_invalid_messages();
  void test_too_many_requests();

private:
  int m_fds[2]{-1, -1};
};

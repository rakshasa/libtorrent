#include "test/helpers/test_main_thread.h"

class test_handshake : public TestFixtureWithMainThread {
  CPPUNIT_TEST_SUITE(test_handshake);

  CPPUNIT_TEST(test_encrypted_bitfield_in_parts);

  CPPUNIT_TEST_SUITE_END();

public:
  void test_encrypted_bitfield_in_parts();
};

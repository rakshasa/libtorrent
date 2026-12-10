#include "helpers/test_fixture.h"

class test_queue_buckets : public test_fixture {
  CPPUNIT_TEST_SUITE(test_queue_buckets);
  CPPUNIT_TEST(test_find);
  CPPUNIT_TEST(test_move);
  CPPUNIT_TEST_SUITE_END();

public:
  void                test_find();
  void                test_move();
};

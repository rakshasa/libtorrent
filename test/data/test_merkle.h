#include "test/helpers/test_fixture.h"

class test_merkle : public test_fixture {
  CPPUNIT_TEST_SUITE(test_merkle);

  CPPUNIT_TEST(test_height);
  CPPUNIT_TEST(test_padding);
  CPPUNIT_TEST(test_file_smaller_than_piece);
  CPPUNIT_TEST(test_file_with_piece_layer);
  CPPUNIT_TEST(test_update_in_parts);
  CPPUNIT_TEST(test_too_many_nodes);

  CPPUNIT_TEST_SUITE_END();

public:
  void test_height();
  void test_padding();
  void test_file_smaller_than_piece();
  void test_file_with_piece_layer();
  void test_update_in_parts();
  void test_too_many_nodes();
};

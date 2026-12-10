#include "config.h"

#include "test_queue_buckets.h"

#include "torrent/container/deque_buckets.h"

CPPUNIT_TEST_SUITE_NAMED_REGISTRATION(test_queue_buckets, "torrent/utils");

void
test_queue_buckets::test_find() {
  torrent::container::deque_buckets<int, 3> buckets;
  auto matches = [](int value) { return value == 7; };

  auto missing = torrent::container::find_if_in_buckets(buckets, matches);
  CPPUNIT_ASSERT_EQUAL(3u, missing.first);
  CPPUNIT_ASSERT(missing.second == buckets.end(2));

  buckets.push_back(1, 2);
  buckets.push_back(1, 7);
  buckets.push_back(2, 7);
  auto found = torrent::container::find_if_in_buckets(buckets, matches);
  CPPUNIT_ASSERT_EQUAL(1u, found.first);
  CPPUNIT_ASSERT_EQUAL(7, *found.second);
  *found.second = 8;

  const auto& const_buckets = buckets;
  auto const_found = torrent::container::find_if_in_buckets(const_buckets, matches);
  CPPUNIT_ASSERT_EQUAL(2u, const_found.first);
  CPPUNIT_ASSERT_EQUAL(7, *const_found.second);
  auto const_missing = torrent::container::find_if_in_buckets(const_buckets, [](int value) { return value == 9; });
  CPPUNIT_ASSERT_EQUAL(3u, const_missing.first);
  CPPUNIT_ASSERT(const_missing.second == const_buckets.end(2));
}

void
test_queue_buckets::test_move() {
  torrent::container::deque_buckets<int, 2> buckets;
  buckets.push_back(0, 1);
  buckets.push_back(0, 2);
  buckets.push_back(0, 3);
  buckets.swap(0, 1);
  CPPUNIT_ASSERT(buckets.empty(0));
  CPPUNIT_ASSERT_EQUAL(3u, buckets.size(1));

  buckets.push_back(0, 4);
  auto first = buckets.begin(1) + 1;
  auto last  = buckets.end(1);
  buckets.insert(0, buckets.end(0), first, last);
  buckets.erase(1, first, last);
  CPPUNIT_ASSERT_EQUAL(3u, buckets.size(0));
  CPPUNIT_ASSERT_EQUAL(1u, buckets.size(1));
  CPPUNIT_ASSERT_EQUAL(4, buckets.front(0));
  CPPUNIT_ASSERT_EQUAL(3, buckets.back(0));
  CPPUNIT_ASSERT_EQUAL(1, buckets.front(1));
}

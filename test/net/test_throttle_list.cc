#include "config.h"

#include "test_throttle_list.h"

#include <array>

#include "net/throttle_list.h"
#include "net/throttle_node.h"

CPPUNIT_TEST_SUITE_REGISTRATION(test_throttle_list);

using torrent::ThrottleList;
using torrent::ThrottleNode;

void
test_throttle_list::test_take_disabled() {
  ThrottleList list;
  ThrottleNode node(30);

  node.set_list_iterator(list.end());
  list.insert(&node);

  CPPUNIT_ASSERT_EQUAL(uint32_t{1 << 20}, list.node_take(&node, 1 << 20));

  // Only what has been sent counts as rate.
  CPPUNIT_ASSERT_EQUAL(uint64_t{0}, node.rate()->total());

  list.node_sent(&node, 1000);
  list.node_return((1 << 20) - 1000);

  CPPUNIT_ASSERT_EQUAL(uint64_t{1000}, node.rate()->total());
  CPPUNIT_ASSERT_EQUAL(uint64_t{1000}, list.rate_slow()->total());
  CPPUNIT_ASSERT_EQUAL(uint32_t{0}, list.unallocated_quota());

  list.erase(&node);
}

void
test_throttle_list::test_take_and_return() {
  ThrottleList list;
  ThrottleNode node(30);

  node.set_list_iterator(list.end());
  list.insert(&node);
  list.enable();

  CPPUNIT_ASSERT_EQUAL(uint32_t{0}, list.node_take(&node, 1 << 20));

  // Quota is first available to what is unthrottled, and a tick later to the nodes.
  list.update_quota(10000);
  list.update_quota(10000);

  CPPUNIT_ASSERT_EQUAL(uint32_t{4000}, list.node_take(&node, 4000));
  CPPUNIT_ASSERT_EQUAL(uint32_t{6000}, list.node_take(&node, 1 << 20));
  CPPUNIT_ASSERT_EQUAL(uint32_t{0}, list.node_take(&node, 1 << 20));

  list.node_return(5000);

  CPPUNIT_ASSERT_EQUAL(uint32_t{5000}, list.node_take(&node, 1 << 20));
  CPPUNIT_ASSERT_EQUAL(uint32_t{0}, list.outstanding_quota());
  CPPUNIT_ASSERT_EQUAL(uint32_t{0}, list.unallocated_quota());

  list.erase(&node);
}

void
test_throttle_list::test_take_before_enabled() {
  ThrottleList list;
  ThrottleNode node(30);

  node.set_list_iterator(list.end());
  list.insert(&node);

  CPPUNIT_ASSERT_EQUAL(uint32_t{1 << 20}, list.node_take(&node, 1 << 20));

  list.enable();
  list.node_return(1 << 20);

  CPPUNIT_ASSERT_EQUAL(uint32_t{0}, list.unallocated_quota());
  CPPUNIT_ASSERT_EQUAL(uint32_t{0}, list.node_take(&node, 1 << 20));

  list.erase(&node);
}

void
test_throttle_list::test_take_is_not_the_nodes() {
  ThrottleList list;
  ThrottleNode node(30);

  node.set_list_iterator(list.end());
  list.enable();
  list.update_quota(16 << 10);
  list.update_quota(16 << 10);
  list.insert(&node);

  CPPUNIT_ASSERT_EQUAL(uint32_t{16 << 10}, list.outstanding_quota());
  CPPUNIT_ASSERT_EQUAL(uint32_t{10000}, list.node_take(&node, 10000));

  // Erasing the node gives back only what it still has.
  list.erase(&node);

  CPPUNIT_ASSERT_EQUAL(uint32_t{0}, list.outstanding_quota());
  CPPUNIT_ASSERT_EQUAL(uint32_t{(16 << 10) - 10000}, list.unallocated_quota());

  list.node_return(10000);

  CPPUNIT_ASSERT_EQUAL(uint32_t{16 << 10}, list.unallocated_quota());
}

// However the nodes take their quota ahead, together they don't get more than there is.
void
test_throttle_list::test_take_shared_by_nodes() {
  constexpr uint32_t tick_quota = 40000;
  constexpr int      tick_count = 50;

  ThrottleList list;
  ThrottleNode first(30);
  ThrottleNode second(30);

  std::array<ThrottleNode*, 2> nodes{&first, &second};
  std::array<uint64_t, 2>      taken{};

  for (auto* node : nodes) {
    node->set_list_iterator(list.end());
    list.insert(node);
  }

  list.enable();

  for (int tick = 1; tick <= tick_count; tick++) {
    list.update_quota(tick_quota);

    for (size_t i = 0; i < nodes.size(); i++) {
      while (list.is_active(nodes[i])) {
        auto quota = list.node_take(nodes[i], 64 << 10);

        taken[i] += quota;

        if (quota == 0)
          list.node_deactivate(nodes[i]);
      }
    }

    CPPUNIT_ASSERT(taken[0] + taken[1] <= uint64_t{tick_quota} * tick);
  }

  CPPUNIT_ASSERT(taken[0] + taken[1] >= uint64_t{tick_quota} * (tick_count - 3));
  CPPUNIT_ASSERT(taken[0] >= uint64_t{tick_quota} * tick_count / 4);
  CPPUNIT_ASSERT(taken[1] >= uint64_t{tick_quota} * tick_count / 4);

  list.erase(&first);
  list.erase(&second);
}

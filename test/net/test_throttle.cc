#include "config.h"

#include "test/net/test_throttle.h"

#include <algorithm>

#include "net/throttle_list.h"
#include "net/throttle_node.h"
#include "torrent/throttle.h"

CPPUNIT_TEST_SUITE_NAMED_REGISTRATION(test_throttle, "net");

// A peer that has something to send after five quiet seconds, with a limit of 4 MiB/s: each 20 ms lets 20 ms' worth through,
// the first ones too. A limit that hands out its quota once a second sends 4 MiB in one burst instead.
void
test_throttle::test_quota_is_spread_over_the_second() {
  constexpr uint32_t max_rate = 4 << 20;
  constexpr int      turns    = 250;

  m_main_thread->test_set_cached_time(0s);

  auto* throttle = torrent::Throttle::create_throttle();
  auto* list     = throttle->throttle_list();

  torrent::ThrottleNode node(30);
  bool                  may_send = true;

  node.set_list_iterator(list->end());
  node.slot_activate() = [&may_send] { may_send = true; };

  throttle->set_max_rate(max_rate);

  for (int turn = 0; turn != turns; ++turn) {
    m_main_thread->test_add_cached_time(20ms);
    m_main_thread->test_process_events_without_cached_time();
  }

  list->insert(&node);

  uint32_t largest_burst{};
  uint32_t total{};

  for (int turn = 0; turn != turns; ++turn) {
    m_main_thread->test_add_cached_time(20ms);
    m_main_thread->test_process_events_without_cached_time();

    uint32_t sent{};

    while (may_send) {
      auto quota = list->node_quota(&node);

      if (quota == 0) {
        may_send = false;
        list->node_deactivate(&node);
        break;
      }

      sent += list->node_used(&node, quota);
    }

    largest_burst = std::max(largest_burst, sent);
    total += sent;
  }

  CPPUNIT_ASSERT(largest_burst <= max_rate / 25);
  CPPUNIT_ASSERT(total >= max_rate / 10 * 48 && total <= max_rate / 10 * 52);

  list->erase(&node);
  throttle->set_max_rate(0);
  torrent::Throttle::destroy_throttle(throttle);
}

#include "config.h"

#include "test/protocol/test_upload_slot_rotation.h"

#include <algorithm>
#include <memory>
#include <vector>

#include "protocol/peer_connection_base.h"
#include "torrent/download/choke_queue.h"
#include "torrent/download/group_entry.h"
#include "torrent/net/socket_address.h"
#include "torrent/peer/peer_info.h"

CPPUNIT_TEST_SUITE_REGISTRATION(test_upload_slot_rotation);

using namespace std::chrono_literals;

namespace {

// A connection that is never opened: the rotation reads its rates and its upload choke state, the upload heuristics its
// peer info.
class up_connection : public torrent::PeerConnectionBase {
public:
  up_connection() :
      m_info(std::make_unique<torrent::PeerInfo>(torrent::sa_make_inet_any().get())) { m_peerInfo = m_info.get(); }
  ~up_connection() override { m_peerInfo = nullptr; }

  void initialize_custom() override {}
  void update_interested() override {}
  int  receive_keepalive() override { return 0; }
  void event_read() override {}
  void event_write() override {}

  void sent(uint32_t bytes) { m_peer_chunks.upload_throttle()->rate()->insert(bytes); }
  void received(uint32_t bytes) { m_peer_chunks.download_throttle()->rate()->insert(bytes); }

private:
  std::unique_ptr<torrent::PeerInfo> m_info;
};

class up_entry : public torrent::group_entry {
public:
  using torrent::group_entry::connection_choked;
  using torrent::group_entry::connection_queued;
  using torrent::group_entry::connection_unchoked;
  using torrent::group_entry::connection_unqueued;
};

// The slot does what PeerConnectionBase::receive_upload_choke does with the entry's lists and the counters.
struct up_rig {
  explicit up_rig(uint32_t slots, torrent::choke_queue::heuristics_enum heuristics = torrent::HEURISTICS_UPLOAD_LEECH) {
    entry.set_max_slots(slots);
    queue.group_container().push_back(&entry);
    queue.set_heuristics(heuristics);
    queue.set_slot_unchoke([](int) {});
    queue.set_slot_can_unchoke([] { return 0; });
    queue.set_slot_connection([this](torrent::PeerConnectionBase* pcb, bool choke) {
      pcb->up_choke()->set_unchoked(!choke);
      pcb->up_choke()->set_time_last_choke(torrent::this_thread::cached_time());

      if (choke) {
        entry.connection_choked(pcb);
        entry.connection_queued(pcb);
        queue.modify_currently_unchoked(-1);
        queue.modify_currently_queued(1);
        choked.push_back(pcb);
      } else {
        entry.connection_unqueued(pcb);
        entry.connection_unchoked(pcb);
        queue.modify_currently_unchoked(1);
        queue.modify_currently_queued(-1);
        unchoked.push_back(pcb);
      }
      return true;
    });
  }

  ~up_rig() {
    // Empty the counters choke_queue's destructor checks.
    queue.modify_currently_unchoked(-static_cast<int>(queue.size_unchoked()));
    queue.modify_currently_queued(-static_cast<int>(queue.size_queued()));
  }

  // A slot holder: unchoked `held` ago, `bytes` sent to it in this second.
  up_connection* holder(uint32_t bytes, std::chrono::microseconds held) {
    auto c = add();
    c->sent(bytes);
    c->up_choke()->set_queued(true);
    c->up_choke()->set_unchoked(true);
    c->up_choke()->set_time_last_choke(torrent::this_thread::cached_time() - held);
    entry.connection_unchoked(c);
    queue.modify_currently_unchoked(1);
    return c;
  }

  // An interested peer waiting for a slot; `last` is when it last got or lost one, 0 for never.
  up_connection* waiting(std::chrono::microseconds last) {
    auto c = add();
    c->up_choke()->set_queued(true);
    c->up_choke()->set_time_last_choke(last);
    entry.connection_queued(c);
    queue.modify_currently_queued(1);
    return c;
  }

  bool holds(torrent::PeerConnectionBase* c) {
    return std::find(entry.unchoked()->begin(), entry.unchoked()->end(), c) != entry.unchoked()->end();
  }

  up_connection* add() {
    connections.push_back(std::make_unique<up_connection>());
    connections.back()->up_choke()->set_entry(&entry);
    return connections.back().get();
  }

  up_entry                                    entry;
  torrent::choke_queue                        queue;
  std::vector<std::unique_ptr<up_connection>> connections;
  std::vector<torrent::PeerConnectionBase*>   choked;
  std::vector<torrent::PeerConnectionBase*>   unchoked;
};

} // namespace

void
test_upload_slot_rotation::test_cycle_rotates_full_seed() {
  m_main_thread->test_set_cached_time(10000s);

  // The same with either upload heuristics: the cycle's own order does not decide.
  for (auto heuristics : { torrent::HEURISTICS_UPLOAD_LEECH, torrent::HEURISTICS_UPLOAD_SEED }) {
    up_rig                      t(9, heuristics); // rotate_count(9) == 2

    std::vector<up_connection*> fast;

    for (uint32_t i = 0; i < 6; i++)
      fast.push_back(t.holder(512 * 1024 * (i + 1), 120s));

    auto slow   = t.holder(16 * 1024, 120s);
    auto slower = t.holder(4 * 1024, 120s);
    auto fresh  = t.holder(0, 5s);  // got its slot 5 s ago: spared
    auto old    = t.waiting(9000s); // lost a slot at 9000 s
    auto never  = t.waiting(0s);    // never had one
    auto newer  = t.waiting(9900s); // lost one at 9900 s

    CPPUNIT_ASSERT(t.queue.cycle(~uint32_t()) == 0);

    CPPUNIT_ASSERT(!t.holds(slower) && !t.holds(slow));
    CPPUNIT_ASSERT(t.holds(fresh));
    CPPUNIT_ASSERT(std::all_of(fast.begin(), fast.end(), [&t](auto c) { return t.holds(c); }));
    CPPUNIT_ASSERT(t.holds(never) && t.holds(old) && !t.holds(newer));
    CPPUNIT_ASSERT(t.entry.unchoked()->size() == 9 && t.entry.queued()->size() == 3);
    CPPUNIT_ASSERT(t.choked.size() == 2 && t.unchoked.size() == 2);
    CPPUNIT_ASSERT(t.choked[0] == slower); // the slowest taker first
    CPPUNIT_ASSERT(t.unchoked[0] == never && t.unchoked[1] == old);
  }
}

void
test_upload_slot_rotation::test_cycle_keeps_a_peer_that_sends_us_data() {
  m_main_thread->test_set_cached_time(10000s);

  up_rig t(4); // rotate_count(4) == 1

  auto   trader = t.holder(1024, 120s); // the slowest taker, but it sends us pieces
  trader->received(256 * 1024);

  auto a = t.holder(64 * 1024, 120s);
  auto b = t.holder(128 * 1024, 120s);
  auto c = t.holder(256 * 1024, 120s);
  auto w = t.waiting(0s);

  t.queue.cycle(~uint32_t());

  CPPUNIT_ASSERT(t.holds(trader) && !t.holds(a) && t.holds(b) && t.holds(c) && t.holds(w));
}

void
test_upload_slot_rotation::test_cycle_limited_by_the_queue() {
  m_main_thread->test_set_cached_time(10000s);

  up_rig                      t(9); // rotate_count(9) == 2, and one waits

  std::vector<up_connection*> holders;

  for (uint32_t i = 0; i < 9; i++)
    holders.push_back(t.holder(1024 * (i + 1), 120s));

  auto w = t.waiting(0s);

  t.queue.cycle(~uint32_t());

  CPPUNIT_ASSERT(t.choked.size() == 1 && t.unchoked.size() == 1);
  CPPUNIT_ASSERT(!t.holds(holders[0]) && t.holds(holders[1]) && t.holds(w));
}

void
test_upload_slot_rotation::test_cycle_spares_the_newcomer() {
  m_main_thread->test_set_cached_time(10000s);

  up_rig t(2); // rotate_count(2) == 1

  auto   a = t.holder(1000, 120s);
  auto   b = t.holder(10, 120s);
  auto   w = t.waiting(0s);

  t.queue.cycle(~uint32_t());

  CPPUNIT_ASSERT(t.holds(a) && t.holds(w) && !t.holds(b));

  // The next cycle 20 s later: the newcomer is inside its grace and keeps its slot; the other holder goes, and the peer
  // whose slot was taken back 20 s ago has waited longest.
  m_main_thread->test_set_cached_time(10020s);
  t.queue.cycle(~uint32_t());

  CPPUNIT_ASSERT(t.holds(w) && t.holds(b) && !t.holds(a));
}

void
test_upload_slot_rotation::test_cycle_all_holders_in_grace() {
  m_main_thread->test_set_cached_time(10000s);

  up_rig t(2);

  auto   a = t.holder(1000, 10s);
  auto   b = t.holder(10, 24s);
  auto   w = t.waiting(0s);

  t.queue.cycle(~uint32_t());

  CPPUNIT_ASSERT(t.holds(a) && t.holds(b) && !t.holds(w));
  CPPUNIT_ASSERT(t.choked.empty() && t.unchoked.empty());
}

void
test_upload_slot_rotation::test_free_slot_is_left_to_the_cycle() {
  m_main_thread->test_set_cached_time(10000s);

  up_rig t(3);

  auto   a = t.holder(1000, 120s);
  auto   b = t.holder(10, 120s);
  auto   w = t.waiting(0s);

  t.queue.cycle(~uint32_t());

  CPPUNIT_ASSERT(t.holds(a) && t.holds(b) && t.holds(w));
  CPPUNIT_ASSERT(t.choked.empty());
}

void
test_upload_slot_rotation::test_unlimited_is_left_alone() {
  m_main_thread->test_set_cached_time(10000s);

  up_rig t(torrent::group_entry::unlimited);

  auto   h = t.holder(0, 120s);
  auto   w = t.waiting(0s);

  t.queue.cycle(~uint32_t());

  CPPUNIT_ASSERT(t.holds(h) && t.holds(w));
  CPPUNIT_ASSERT(t.choked.empty());
}

void
test_upload_slot_rotation::test_nothing_waiting() {
  m_main_thread->test_set_cached_time(10000s);

  up_rig t(2);

  t.holder(1000, 120s);
  t.holder(10, 120s);

  t.queue.cycle(~uint32_t());

  CPPUNIT_ASSERT(t.choked.empty() && t.unchoked.empty());
}

void
test_upload_slot_rotation::test_balance_does_not_rotate() {
  m_main_thread->test_set_cached_time(10000s);

  up_rig t(2);

  t.holder(1000, 120s);
  t.holder(10, 120s);
  t.waiting(0s);

  t.queue.balance();

  CPPUNIT_ASSERT(t.choked.empty() && t.unchoked.empty());
}

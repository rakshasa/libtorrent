#include "config.h"

#include "test_tracker_udp.h"

#include <chrono>
#include <future>
#include <memory>
#include <string>

#include "silent_tracker.h"
#include "torrent/download_info.h"
#include "torrent/runtime/network_config.h"
#include "torrent/runtime/runtime.h"
#include "torrent/system/callbacks.h"
#include "torrent/system/poll.h"
#include "tracker/thread_tracker.h"
#include "tracker/tracker_list.h"
#include "tracker/udp_router.h"

CPPUNIT_TEST_SUITE_NAMED_REGISTRATION(test_tracker_quick_shutdown, "tracker");
CPPUNIT_TEST_SUITE_NAMED_REGISTRATION(test_tracker_udp, "tracker");

using namespace torrent::tracker;

namespace {

class udp_tracker_list : public torrent::TrackerList {
public:
  explicit udp_tracker_list(torrent::DownloadInfo& info) {
    set_info(&info);
    set_key(1);

    info.slot_left()      = [] { return 0; };
    info.slot_completed() = [] { return 0; };
    slot_failure()        = [](auto, const auto&) {};
  }

  ~udp_tracker_list() { clear(); }
};

void
wait_for_tracker_callbacks() {
  auto barrier = std::make_shared<std::promise<void>>();
  auto ready   = barrier->get_future();

  torrent::tracker_thread::callback([barrier] { barrier->set_value(); });
  CPPUNIT_ASSERT(ready.wait_for(5s) == std::future_status::ready);
}

}

void
test_tracker_quick_shutdown::test_before_tracker_thread() {
  torrent::runtime::quick_shutdown();

  CPPUNIT_ASSERT(torrent::runtime::is_shutting_down());
  CPPUNIT_ASSERT(torrent::runtime::is_quick_shutting_down());
}

void
test_tracker_udp::test_bind_address_change_reports_failure() {
  silent_tracker        silent;
  torrent::DownloadInfo info;
  udp_tracker_list      trackers(info);

  auto url = "udp://" + torrent::sa_pretty_str(silent.address.get()) + "/announce";

  CPPUNIT_ASSERT(trackers.insert_url(0, url));

  auto& tracker = trackers.at(0);

  trackers.send_event(tracker, TrackerState::EVENT_STARTED);
  wait_for_tracker_callbacks();

  CPPUNIT_ASSERT(tracker.is_requesting());

  auto* network_config = torrent::runtime::network_config();
  network_config->set_bind_address("127.0.0.1");
  network_config->force_notify_changes();
  wait_for_tracker_callbacks();
  m_main_thread->test_process_events_without_cached_time();

  CPPUNIT_ASSERT(!tracker.is_requesting());
  CPPUNIT_ASSERT_EQUAL(1u, tracker.state().failed_counter());
}

void
test_tracker_udp::test_quick_shutdown() {
  silent_tracker        silent;
  torrent::DownloadInfo info;
  udp_tracker_list      trackers(info);

  auto url          = "udp://" + torrent::sa_pretty_str(silent.address.get()) + "/announce";
  auto inet6_router = torrent::ThreadTracker::thread_tracker()->udp_inet6_router();

  CPPUNIT_ASSERT(trackers.insert_url(0, url));
  CPPUNIT_ASSERT(trackers.insert_url(1, url));

  trackers.send_event(trackers.at(0), TrackerState::EVENT_STARTED);
  torrent::runtime::shutdown();
  trackers.send_event(trackers.at(1), TrackerState::EVENT_STOPPED);
  wait_for_tracker_callbacks();

  CPPUNIT_ASSERT(trackers.at(0).is_requesting_not_dht_scrape_disownable());
  CPPUNIT_ASSERT(trackers.at(1).is_requesting_not_dht_scrape_disownable());
  CPPUNIT_ASSERT(trackers.at(1).state().latest_event() == TrackerState::EVENT_STOPPED);

  torrent::runtime::quick_shutdown();
  wait_for_tracker_callbacks();

  CPPUNIT_ASSERT(!trackers.has_active_not_dht_scrape_disownable());
  CPPUNIT_ASSERT(!inet6_router->is_open());
  m_main_thread->test_process_events_without_cached_time();
  CPPUNIT_ASSERT_EQUAL(0u, trackers.at(0).state().failed_counter());
  CPPUNIT_ASSERT_EQUAL(0u, trackers.at(1).state().failed_counter());

  auto poll_start = std::chrono::steady_clock::now();
  torrent::this_thread::poll()->do_poll(3s);
  auto poll_time = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - poll_start);

  CPPUNIT_ASSERT_MESSAGE("main poll waited " + std::to_string(poll_time.count()) + " ms", poll_time < 2s);

  trackers.send_event(trackers.at(0), TrackerState::EVENT_STOPPED);
  wait_for_tracker_callbacks();
  m_main_thread->test_process_events_without_cached_time();

  CPPUNIT_ASSERT(!trackers.has_active());
  CPPUNIT_ASSERT_EQUAL(0u, trackers.at(0).state().failed_counter());
}

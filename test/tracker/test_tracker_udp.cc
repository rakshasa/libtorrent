#include "config.h"

#include "test_tracker_udp.h"

#include "helpers/test_utils.h"
#include "helpers/tracker_test.h"
#include "silent_tracker.h"
#include "torrent/download_info.h"
#include "torrent/runtime/runtime.h"
#include "tracker/tracker_list.h"

CPPUNIT_TEST_SUITE_NAMED_REGISTRATION(test_tracker_udp, "tracker");

using namespace torrent::tracker;

namespace {

class announce_tracker_list : public torrent::TrackerList {
public:
  explicit announce_tracker_list(torrent::DownloadInfo& info) {
    set_info(&info);
    set_key(1);

    info.slot_left()      = [] { return 0; };
    info.slot_completed() = [] { return 0; };
  }

  ~announce_tracker_list() { clear(); }
};

}

void
test_tracker_udp::test_quick_shutdown() {
  silent_tracker        silent;
  torrent::DownloadInfo info;
  announce_tracker_list trackers(info);

  auto url = "udp://" + torrent::sa_pretty_str(silent.address.get()) + "/announce";

  CPPUNIT_ASSERT(trackers.insert_url(0, url));

  trackers.send_event(trackers.at(0), TrackerState::EVENT_STARTED);
  CPPUNIT_ASSERT(wait_for_true([&] { return trackers.at(0).state().is_requesting(); }));

  torrent::runtime::shutdown();
  CPPUNIT_ASSERT(trackers.has_active_not_dht_scrape_disownable());

  torrent::runtime::quick_shutdown();
  CPPUNIT_ASSERT(trackers.at(0).is_requesting());
  CPPUNIT_ASSERT(!trackers.has_active_not_dht_scrape_disownable());

  trackers.insert(TrackerTest::new_tracker(&trackers, 1, "", TrackerState::flag_enabled | TrackerState::flag_requesting));
  CPPUNIT_ASSERT(trackers.has_active_not_dht_scrape_disownable());
}

void
test_tracker_udp::test_quick_shutdown_stopped() {
  silent_tracker        silent;
  torrent::DownloadInfo info;
  announce_tracker_list trackers(info);

  auto url = "udp://" + torrent::sa_pretty_str(silent.address.get()) + "/announce";

  CPPUNIT_ASSERT(trackers.insert_url(0, url));

  trackers.send_event(trackers.at(0), TrackerState::EVENT_STOPPED);
  CPPUNIT_ASSERT(wait_for_true([&] { return trackers.at(0).state().is_requesting(); }));

  torrent::runtime::quick_shutdown();
  CPPUNIT_ASSERT(trackers.has_active_not_dht_scrape_disownable());
}

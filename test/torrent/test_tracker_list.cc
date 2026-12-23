#include "config.h"

#include "test/torrent/test_tracker_list.h"

#include <algorithm>
#include <netinet/in.h>
#include <string>
#include <sys/socket.h>
#include <unistd.h>

#include "net/address_list.h"
#include "torrent/utils/uri_parser.h"

CPPUNIT_TEST_SUITE_REGISTRATION(TestTrackerList);

void
process_main_and_tracker(TestFixtureWithMainNetTrackerThread* fixture) {
  std::this_thread::sleep_for(100ms);
  fixture->m_main_thread->test_process_events_without_cached_time();
  std::this_thread::sleep_for(100ms);
}

void
TestTrackerList::test_basic() {
  TRACKER_LIST_SETUP();
  TRACKER_INSERT(0, tracker_0);

  CPPUNIT_ASSERT(tracker_0 == tracker_list.at(0));

  CPPUNIT_ASSERT(std::distance(tracker_list.begin_group(0), tracker_list.end_group(0)) == 1);

  auto usable_itr = std::find_if(tracker_list.begin(), tracker_list.end(), std::mem_fn(&torrent::tracker::Tracker::is_usable));
  CPPUNIT_ASSERT(usable_itr != tracker_list.end());
}

void
TestTrackerList::test_enable() {
  TRACKER_LIST_SETUP();
  int enabled_counter = 0;
  int disabled_counter = 0;

  tracker_list.slot_tracker_enabled() = std::bind(&increment_value_void, &enabled_counter);
  tracker_list.slot_tracker_disabled() = std::bind(&increment_value_void, &disabled_counter);

  TRACKER_INSERT(0, tracker_0);
  TRACKER_INSERT(1, tracker_1);
  CPPUNIT_ASSERT(enabled_counter == 2 && disabled_counter == 0);

  tracker_0.enable(); tracker_1.enable();
  CPPUNIT_ASSERT(enabled_counter == 2 && disabled_counter == 0);

  tracker_0.disable(); tracker_1.enable();
  CPPUNIT_ASSERT(enabled_counter == 2 && disabled_counter == 1);

  tracker_1.disable(); tracker_0.disable();
  CPPUNIT_ASSERT(enabled_counter == 2 && disabled_counter == 2);

  tracker_0.enable(); tracker_1.enable();
  tracker_0.enable(); tracker_1.enable();
  CPPUNIT_ASSERT(enabled_counter == 4 && disabled_counter == 2);
}

void
TestTrackerList::test_close() {
  TRACKER_LIST_SETUP();

  TRACKER_INSERT(0, tracker_0);
  TRACKER_INSERT(0, tracker_1);
  TRACKER_INSERT(0, tracker_2);
  TRACKER_INSERT(0, tracker_3);

  tracker_list.send_event(tracker_list.at(0), torrent::tracker::TrackerState::EVENT_NONE);
  tracker_list.send_event(tracker_list.at(1), torrent::tracker::TrackerState::EVENT_STARTED);
  tracker_list.send_event(tracker_list.at(2), torrent::tracker::TrackerState::EVENT_STOPPED);
  tracker_list.send_event(tracker_list.at(3), torrent::tracker::TrackerState::EVENT_COMPLETED);

  process_main_and_tracker(this);

  CPPUNIT_ASSERT(tracker_0.is_requesting());
  CPPUNIT_ASSERT(tracker_1.is_requesting());
  CPPUNIT_ASSERT(tracker_2.is_requesting());
  CPPUNIT_ASSERT(tracker_3.is_requesting());

  // tracker_list.close_all_excluding((1 << torrent::tracker::TrackerState::EVENT_STARTED) | (1 << torrent::tracker::TrackerState::EVENT_STOPPED));

  // CPPUNIT_ASSERT(!tracker_0.is_requesting());
  // CPPUNIT_ASSERT(tracker_1.is_requesting());
  // CPPUNIT_ASSERT(tracker_2.is_requesting());
  // CPPUNIT_ASSERT(!tracker_3.is_requesting());

  // tracker_list.close_all();

  // CPPUNIT_ASSERT(!tracker_0.is_requesting());
  // CPPUNIT_ASSERT(!tracker_1.is_requesting());
  // CPPUNIT_ASSERT(!tracker_2.is_requesting());
  // CPPUNIT_ASSERT(!tracker_3.is_requesting());

  // tracker_list.send_event(tracker_list.at(0), torrent::tracker::TrackerState::EVENT_NONE);
  // tracker_list.send_event(tracker_list.at(1), torrent::tracker::TrackerState::EVENT_STARTED);
  // tracker_list.send_event(tracker_list.at(2), torrent::tracker::TrackerState::EVENT_STOPPED);
  // tracker_list.send_event(tracker_list.at(3), torrent::tracker::TrackerState::EVENT_COMPLETED);

  // tracker_list.close_all_excluding((1 << torrent::tracker::TrackerState::EVENT_NONE) | (1 << torrent::tracker::TrackerState::EVENT_COMPLETED));

  // CPPUNIT_ASSERT(tracker_0.is_requesting());
  // CPPUNIT_ASSERT(!tracker_1.is_requesting());
  // CPPUNIT_ASSERT(!tracker_2.is_requesting());
  // CPPUNIT_ASSERT(tracker_3.is_requesting());
}

void
TestTrackerList::test_cancel_pending_udp_requests() {
  TRACKER_LIST_SETUP();

  auto fd = ::socket(AF_INET, SOCK_DGRAM, 0);
  CPPUNIT_ASSERT(fd != -1);

  sockaddr_in address{};
  address.sin_family      = AF_INET;
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

  CPPUNIT_ASSERT(::bind(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0);

  socklen_t address_size = sizeof(address);
  CPPUNIT_ASSERT(::getsockname(fd, reinterpret_cast<sockaddr*>(&address), &address_size) == 0);

  TestTrackerListWrapper(&tracker_list).set_key(1);
  auto url = "udp://127.0.0.1:" + std::to_string(ntohs(address.sin_port));

  CPPUNIT_ASSERT(tracker_list.insert_url(0, url));

  tracker_list.send_event(tracker_list.back(), torrent::tracker::TrackerState::EVENT_STARTED);
  process_main_and_tracker(this);

  CPPUNIT_ASSERT(tracker_list.back().is_requesting());

  tracker_list.cancel_pending_udp_requests();
  process_main_and_tracker(this);

  CPPUNIT_ASSERT(!tracker_list.back().is_requesting());

  tracker_list.clear();
  std::this_thread::sleep_for(100ms);
  ::close(fd);
}

// Test clear.

void
TestTrackerList::test_tracker_flags() {
  TRACKER_LIST_SETUP();

  tracker_list.insert(TrackerTest::new_tracker(&tracker_list, 0, ""));
  tracker_list.insert(TrackerTest::new_tracker(&tracker_list, 0, "", 0));
  tracker_list.insert(TrackerTest::new_tracker(&tracker_list, 0, "", torrent::tracker::TrackerState::flag_enabled));
  tracker_list.insert(TrackerTest::new_tracker(&tracker_list, 0, "", torrent::tracker::TrackerState::flag_extra_tracker));
  tracker_list.insert(TrackerTest::new_tracker(&tracker_list, 0, "", torrent::tracker::TrackerState::flag_enabled | torrent::tracker::TrackerState::flag_extra_tracker));

  CPPUNIT_ASSERT((TrackerTest::test_flags(tracker_list.at(0)) & 0xff) == torrent::tracker::TrackerState::flag_enabled);
  CPPUNIT_ASSERT((TrackerTest::test_flags(tracker_list.at(1)) & 0xff) == 0);
  CPPUNIT_ASSERT((TrackerTest::test_flags(tracker_list.at(2)) & 0xff) == torrent::tracker::TrackerState::flag_enabled);
  CPPUNIT_ASSERT((TrackerTest::test_flags(tracker_list.at(3)) & 0xff) == torrent::tracker::TrackerState::flag_extra_tracker);
  CPPUNIT_ASSERT((TrackerTest::test_flags(tracker_list.at(4)) & 0xff) == (torrent::tracker::TrackerState::flag_enabled | torrent::tracker::TrackerState::flag_extra_tracker));

  tracker_list.clear();
  std::this_thread::sleep_for(100ms);
}

void
TestTrackerList::test_find_url() {
  TRACKER_LIST_SETUP();

  tracker_list.insert(TrackerTest::new_tracker(&tracker_list, 0, "http://1"));
  tracker_list.insert(TrackerTest::new_tracker(&tracker_list, 0, "http://2"));
  tracker_list.insert(TrackerTest::new_tracker(&tracker_list, 1, "http://3"));

  CPPUNIT_ASSERT(tracker_list.find_url("http://") == tracker_list.end());

  CPPUNIT_ASSERT(tracker_list.find_url("http://1") != tracker_list.end());
  CPPUNIT_ASSERT(*tracker_list.find_url("http://1") == tracker_list.at(0));

  CPPUNIT_ASSERT(tracker_list.find_url("http://2") != tracker_list.end());
  CPPUNIT_ASSERT(*tracker_list.find_url("http://2") == tracker_list.at(1));

  CPPUNIT_ASSERT(tracker_list.find_url("http://3") != tracker_list.end());
  CPPUNIT_ASSERT(*tracker_list.find_url("http://3") == tracker_list.at(2));

  tracker_list.clear();
  std::this_thread::sleep_for(100ms);
}

void
TestTrackerList::test_can_scrape() {
  TRACKER_LIST_SETUP();

  tracker_list.insert_url(0, "http://example.com/announce");
  CPPUNIT_ASSERT(tracker_list.back().is_scrapable());
  CPPUNIT_ASSERT(torrent::utils::uri_generate_scrape_url(tracker_list.back().url()) ==
                 "http://example.com/scrape");

  tracker_list.insert_url(0, "http://example.com/x/announce");
  CPPUNIT_ASSERT(tracker_list.back().is_scrapable());
  CPPUNIT_ASSERT(torrent::utils::uri_generate_scrape_url(tracker_list.back().url()) ==
                 "http://example.com/x/scrape");

  tracker_list.insert_url(0, "http://example.com/announce.php");
  CPPUNIT_ASSERT(tracker_list.back().is_scrapable());
  CPPUNIT_ASSERT(torrent::utils::uri_generate_scrape_url(tracker_list.back().url()) ==
                 "http://example.com/scrape.php");

  tracker_list.insert_url(0, "http://example.com/a");
  CPPUNIT_ASSERT(!tracker_list.back().is_scrapable());

  tracker_list.insert_url(0, "http://example.com/announce?x2%0644");
  CPPUNIT_ASSERT(tracker_list.back().is_scrapable());
  CPPUNIT_ASSERT(torrent::utils::uri_generate_scrape_url(tracker_list.back().url()) ==
                 "http://example.com/scrape?x2%0644");

  tracker_list.insert_url(0, "http://example.com/announce?x=2/4");
  CPPUNIT_ASSERT(!tracker_list.back().is_scrapable());

  tracker_list.insert_url(0, "http://example.com/x%064announce");
  CPPUNIT_ASSERT(!tracker_list.back().is_scrapable());

  tracker_list.clear();
  std::this_thread::sleep_for(100ms);
}

void
TestTrackerList::test_single_success() {
  TRACKER_LIST_SETUP();
  TRACKER_INSERT(0, tracker_0);

  auto tracker_0_worker = TrackerTest::test_worker(tracker_0);

  CPPUNIT_ASSERT(!tracker_0.is_requesting());
  CPPUNIT_ASSERT(!tracker_0.is_requesting_not_scrape());
  CPPUNIT_ASSERT(!tracker_0_worker->is_open());
  CPPUNIT_ASSERT(tracker_0_worker->requesting_state() == -1);
  CPPUNIT_ASSERT(tracker_0.state().latest_event() == torrent::tracker::TrackerState::EVENT_NONE);

  tracker_list.send_event(tracker_list.at(0), torrent::tracker::TrackerState::EVENT_STARTED);

  process_main_and_tracker(this);

  CPPUNIT_ASSERT(tracker_0.is_requesting());
  CPPUNIT_ASSERT(tracker_0.is_requesting_not_scrape());
  CPPUNIT_ASSERT(tracker_0_worker->is_open());
  CPPUNIT_ASSERT(tracker_0_worker->requesting_state() == torrent::tracker::TrackerState::EVENT_STARTED);
  CPPUNIT_ASSERT(tracker_0.state().latest_event() == torrent::tracker::TrackerState::EVENT_STARTED);

  CPPUNIT_ASSERT(tracker_0_worker->trigger_success());

  CPPUNIT_ASSERT(!tracker_0.is_requesting());
  CPPUNIT_ASSERT(!tracker_0.is_requesting_not_scrape());
  CPPUNIT_ASSERT(!tracker_0_worker->is_open());
  CPPUNIT_ASSERT(tracker_0_worker->requesting_state() == -1);
  CPPUNIT_ASSERT(tracker_0.state().latest_event() == torrent::tracker::TrackerState::EVENT_STARTED);

  CPPUNIT_ASSERT(success_counter == 1 && failure_counter == 0);
  CPPUNIT_ASSERT(tracker_0.state().success_counter() == 1);
  CPPUNIT_ASSERT(tracker_0.state().failed_counter() == 0);

  tracker_list.clear();
  std::this_thread::sleep_for(100ms);
}

void
TestTrackerList::test_single_failure() {
  TRACKER_LIST_SETUP();
  TRACKER_INSERT(0, tracker_0);

  auto tracker_0_worker = TrackerTest::test_worker(tracker_0);

  tracker_list.send_event(tracker_list.at(0), torrent::tracker::TrackerState::EVENT_NONE);
  CPPUNIT_ASSERT(tracker_0_worker->trigger_failure());

  CPPUNIT_ASSERT(!tracker_0.is_requesting());
  CPPUNIT_ASSERT(!tracker_0_worker->is_open());
  CPPUNIT_ASSERT(tracker_0_worker->requesting_state() == -1);

  CPPUNIT_ASSERT(success_counter == 0 && failure_counter == 1);
  CPPUNIT_ASSERT(tracker_0.state().success_counter() == 0);
  CPPUNIT_ASSERT(tracker_0.state().failed_counter() == 1);

  tracker_list.send_event(tracker_list.at(0), torrent::tracker::TrackerState::EVENT_NONE);
  CPPUNIT_ASSERT(tracker_0_worker->trigger_success());

  CPPUNIT_ASSERT(success_counter == 1 && failure_counter == 1);
  CPPUNIT_ASSERT(tracker_0.state().success_counter() == 1);
  CPPUNIT_ASSERT(tracker_0.state().failed_counter() == 0);

  tracker_list.clear();
  std::this_thread::sleep_for(100ms);
}

void
TestTrackerList::test_single_closing() {
  TRACKER_LIST_SETUP();
  TRACKER_INSERT(0, tracker_0);

  auto tracker_0_worker = TrackerTest::test_worker(tracker_0);

  CPPUNIT_ASSERT(!tracker_0_worker->is_open());

  tracker_0_worker->set_close_on_done(false);
  tracker_list.send_event(tracker_list.at(0), torrent::tracker::TrackerState::EVENT_NONE);

  process_main_and_tracker(this);

  CPPUNIT_ASSERT(tracker_0_worker->is_open());
  CPPUNIT_ASSERT(tracker_0_worker->trigger_success());

  CPPUNIT_ASSERT(!tracker_0.is_requesting());
  CPPUNIT_ASSERT(tracker_0_worker->is_open());

  // tracker_list.close_all();
  // tracker_list.clear_stats();

  // CPPUNIT_ASSERT(!tracker_0_worker->is_open());
  // CPPUNIT_ASSERT(tracker_0.state().success_counter() == 0);
  // CPPUNIT_ASSERT(tracker_0.state().failed_counter() == 0);

  tracker_list.clear();
  std::this_thread::sleep_for(100ms);
}

void
TestTrackerList::test_multiple_success() {
  TRACKER_LIST_SETUP();

  TRACKER_INSERT(0, tracker_0_0);
  TRACKER_INSERT(0, tracker_0_1);
  TRACKER_INSERT(1, tracker_1_0);
  TRACKER_INSERT(1, tracker_1_1);

  auto tracker_0_0_worker = TrackerTest::test_worker(tracker_0_0);
  auto tracker_0_1_worker = TrackerTest::test_worker(tracker_0_1);
  auto tracker_1_1_worker = TrackerTest::test_worker(tracker_1_1);

  CPPUNIT_ASSERT(!tracker_0_0.is_requesting());
  CPPUNIT_ASSERT(!tracker_0_1.is_requesting());
  CPPUNIT_ASSERT(!tracker_1_0.is_requesting());
  CPPUNIT_ASSERT(!tracker_1_1.is_requesting());

  tracker_list.send_event(tracker_list.at(0), torrent::tracker::TrackerState::EVENT_NONE);

  process_main_and_tracker(this);

  CPPUNIT_ASSERT(tracker_0_0.is_requesting());
  CPPUNIT_ASSERT(!tracker_0_1.is_requesting());
  CPPUNIT_ASSERT(!tracker_1_0.is_requesting());
  CPPUNIT_ASSERT(!tracker_1_1.is_requesting());

  CPPUNIT_ASSERT(tracker_0_0_worker->trigger_success());

  CPPUNIT_ASSERT(!tracker_0_0.is_requesting());
  CPPUNIT_ASSERT(!tracker_0_1.is_requesting());
  CPPUNIT_ASSERT(!tracker_1_0.is_requesting());
  CPPUNIT_ASSERT(!tracker_1_1.is_requesting());

  tracker_list.send_event(tracker_list.at(1), torrent::tracker::TrackerState::EVENT_NONE);
  tracker_list.send_event(tracker_list.at(3), torrent::tracker::TrackerState::EVENT_NONE);

  process_main_and_tracker(this);

  CPPUNIT_ASSERT(!tracker_0_0.is_requesting());
  CPPUNIT_ASSERT(tracker_0_1.is_requesting());
  CPPUNIT_ASSERT(!tracker_1_0.is_requesting());
  CPPUNIT_ASSERT(tracker_1_1.is_requesting());

  CPPUNIT_ASSERT(tracker_1_1_worker->trigger_success());

  CPPUNIT_ASSERT(!tracker_0_0.is_requesting());
  CPPUNIT_ASSERT(tracker_0_1.is_requesting());
  CPPUNIT_ASSERT(!tracker_1_0.is_requesting());
  CPPUNIT_ASSERT(!tracker_1_1.is_requesting());

  CPPUNIT_ASSERT(tracker_0_1_worker->trigger_success());

  CPPUNIT_ASSERT(!tracker_0_0.is_requesting());
  CPPUNIT_ASSERT(!tracker_0_1.is_requesting());
  CPPUNIT_ASSERT(!tracker_1_0.is_requesting());
  CPPUNIT_ASSERT(!tracker_1_1.is_requesting());

  CPPUNIT_ASSERT(success_counter == 3 && failure_counter == 0);

  tracker_list.clear();
  std::this_thread::sleep_for(100ms);
}

void
TestTrackerList::test_scrape_success() {
  TRACKER_LIST_SETUP();
  TRACKER_INSERT(0, tracker_0);

  auto tracker_0_worker = TrackerTest::test_worker(tracker_0);

  tracker_0_worker->set_scrapable();
  tracker_list.send_scrape(tracker_0);

  process_main_and_tracker(this);

  CPPUNIT_ASSERT(tracker_0.is_requesting());
  CPPUNIT_ASSERT(!tracker_0.is_requesting_not_scrape());
  CPPUNIT_ASSERT(tracker_0_worker->is_open());
  CPPUNIT_ASSERT(tracker_0_worker->requesting_state() == torrent::tracker::TrackerState::EVENT_SCRAPE);
  CPPUNIT_ASSERT(tracker_0.state().latest_event() == torrent::tracker::TrackerState::EVENT_SCRAPE);

  CPPUNIT_ASSERT(tracker_0_worker->trigger_scrape());

  CPPUNIT_ASSERT(!tracker_0.is_requesting());
  CPPUNIT_ASSERT(!tracker_0.is_requesting_not_scrape());
  CPPUNIT_ASSERT(!tracker_0_worker->is_open());
  CPPUNIT_ASSERT(tracker_0_worker->requesting_state() == -1);
  CPPUNIT_ASSERT(tracker_0.state().latest_event() == torrent::tracker::TrackerState::EVENT_SCRAPE);

  CPPUNIT_ASSERT(success_counter == 0 && failure_counter == 0);
  CPPUNIT_ASSERT(scrape_success_counter == 1 && scrape_failure_counter == 0);
  CPPUNIT_ASSERT(tracker_0.state().success_counter() == 0);
  CPPUNIT_ASSERT(tracker_0.state().failed_counter() == 0);
  CPPUNIT_ASSERT(tracker_0.state().scrape_counter() == 1);

  tracker_list.clear();
  std::this_thread::sleep_for(100ms);
}

static const std::string hostile_tracker_message =
  std::string("evil\x1b[31m\x1b]0;xterm-title\x07\r\nforged log line\x7f\xc3\xa9") + std::string(4096, 'a');

static bool
has_unprintable_bytes(const std::string& str) {
  return std::any_of(str.begin(), str.end(), [](char c) { return c < 0x20 || c > 0x7e; });
}

void
TestTrackerList::test_failure_message_sanitized() {
  TRACKER_LIST_SETUP();
  TRACKER_INSERT(0, tracker_0);

  std::string received_msg;

  tracker_list.slot_failure() = [&failure_counter, &received_msg](torrent::tracker::Tracker, const std::string& msg) {
      failure_counter++;
      received_msg = msg;
    };

  auto tracker_0_worker = TrackerTest::test_worker(tracker_0);

  tracker_list.send_event(tracker_list.at(0), torrent::tracker::TrackerState::EVENT_NONE);
  CPPUNIT_ASSERT(tracker_0_worker->trigger_failure(hostile_tracker_message));

  CPPUNIT_ASSERT(failure_counter == 1);
  CPPUNIT_ASSERT(!received_msg.empty());
  CPPUNIT_ASSERT(!has_unprintable_bytes(received_msg));
  CPPUNIT_ASSERT(received_msg.size() <= 512);

  tracker_list.clear();
  std::this_thread::sleep_for(100ms);
}

void
TestTrackerList::test_error_message() {
  TRACKER_LIST_SETUP();
  TRACKER_INSERT(0, tracker_0);

  auto tracker_0_worker = TrackerTest::test_worker(tracker_0);

  CPPUNIT_ASSERT(tracker_0.error_message().empty());
  CPPUNIT_ASSERT(tracker_0.warning_message().empty());

  tracker_list.send_event(tracker_list.at(0), torrent::tracker::TrackerState::EVENT_NONE);
  CPPUNIT_ASSERT(tracker_0_worker->trigger_failure(hostile_tracker_message));

  auto error_msg = tracker_0.error_message();
  CPPUNIT_ASSERT(error_msg.starts_with("evil"));
  CPPUNIT_ASSERT(!has_unprintable_bytes(error_msg));
  CPPUNIT_ASSERT(error_msg.size() <= 512);

  tracker_list.send_event(tracker_list.at(0), torrent::tracker::TrackerState::EVENT_NONE);
  CPPUNIT_ASSERT(tracker_0_worker->trigger_success());
  CPPUNIT_ASSERT(tracker_0.error_message().empty());

  tracker_list.send_event(tracker_list.at(0), torrent::tracker::TrackerState::EVENT_NONE);
  CPPUNIT_ASSERT(tracker_0_worker->trigger_failure("Tracker is down"));
  CPPUNIT_ASSERT(tracker_0.error_message() == "Tracker is down");

  tracker_list.clear_stats();
  CPPUNIT_ASSERT(tracker_0.error_message().empty());

  tracker_list.clear();
  std::this_thread::sleep_for(100ms);
}

void
TestTrackerList::test_warning_message() {
  TRACKER_LIST_SETUP();
  TRACKER_INSERT(0, tracker_0);

  auto tracker_0_worker = TrackerTest::test_worker(tracker_0);

  tracker_0_worker->set_scrapable();

  tracker_list.send_event(tracker_list.at(0), torrent::tracker::TrackerState::EVENT_NONE);
  CPPUNIT_ASSERT(tracker_0_worker->trigger_no_peer_warning("Download slot limit reached"));

  CPPUNIT_ASSERT(success_counter == 1 && failure_counter == 0);
  CPPUNIT_ASSERT(tracker_0.state().failed_counter() == 0);
  CPPUNIT_ASSERT(tracker_0.error_message().empty());
  CPPUNIT_ASSERT(tracker_0.warning_message() == "Download slot limit reached");

  tracker_list.send_event(tracker_list.at(0), torrent::tracker::TrackerState::EVENT_NONE);
  CPPUNIT_ASSERT(tracker_0_worker->trigger_success());
  CPPUNIT_ASSERT(tracker_0.warning_message().empty());

  tracker_list.send_event(tracker_list.at(0), torrent::tracker::TrackerState::EVENT_NONE);
  CPPUNIT_ASSERT(tracker_0_worker->trigger_no_peer_warning(hostile_tracker_message));

  auto warning_msg = tracker_0.warning_message();
  CPPUNIT_ASSERT(warning_msg.starts_with("evil"));
  CPPUNIT_ASSERT(!has_unprintable_bytes(warning_msg));
  CPPUNIT_ASSERT(warning_msg.size() <= 512);

  tracker_list.send_event(tracker_list.at(0), torrent::tracker::TrackerState::EVENT_NONE);
  CPPUNIT_ASSERT(tracker_0_worker->trigger_no_peer_warning("Rate limit exceeded. Please wait."));

  tracker_list.send_scrape(tracker_0);
  process_main_and_tracker(this);
  CPPUNIT_ASSERT(tracker_0_worker->trigger_scrape());
  CPPUNIT_ASSERT(scrape_success_counter == 1);
  CPPUNIT_ASSERT(tracker_0.warning_message() == "Rate limit exceeded. Please wait.");

  tracker_list.send_event(tracker_list.at(0), torrent::tracker::TrackerState::EVENT_NONE);
  CPPUNIT_ASSERT(tracker_0_worker->trigger_failure("Tracker is down"));
  CPPUNIT_ASSERT(tracker_0.error_message() == "Tracker is down");
  CPPUNIT_ASSERT(tracker_0.warning_message() == "Rate limit exceeded. Please wait.");

  tracker_list.send_event(tracker_list.at(0), torrent::tracker::TrackerState::EVENT_NONE);
  CPPUNIT_ASSERT(tracker_0_worker->trigger_success());
  CPPUNIT_ASSERT(tracker_0.error_message().empty());
  CPPUNIT_ASSERT(tracker_0.warning_message().empty());

  tracker_list.send_event(tracker_list.at(0), torrent::tracker::TrackerState::EVENT_NONE);
  CPPUNIT_ASSERT(tracker_0_worker->trigger_no_peer_warning("Download slot limit reached"));

  tracker_list.clear_stats();
  CPPUNIT_ASSERT(tracker_0.warning_message().empty());

  tracker_list.clear();
  std::this_thread::sleep_for(100ms);
}

void
TestTrackerList::test_scrape_failure_message_sanitized() {
  TRACKER_LIST_SETUP();
  TRACKER_INSERT(0, tracker_0);

  std::string received_msg;

  tracker_list.slot_scrape_failure() = [&scrape_failure_counter, &received_msg](torrent::tracker::Tracker, const std::string& msg) {
      scrape_failure_counter++;
      received_msg = msg;
    };

  auto tracker_0_worker = TrackerTest::test_worker(tracker_0);

  tracker_0_worker->set_scrapable();
  tracker_list.send_scrape(tracker_0);

  CPPUNIT_ASSERT(tracker_0_worker->trigger_failure(hostile_tracker_message));

  CPPUNIT_ASSERT(scrape_failure_counter == 1);
  CPPUNIT_ASSERT(!received_msg.empty());
  CPPUNIT_ASSERT(!has_unprintable_bytes(received_msg));
  CPPUNIT_ASSERT(received_msg.size() <= 512);

  tracker_list.clear();
  std::this_thread::sleep_for(100ms);
}

void
TestTrackerList::test_scrape_failure() {
  TRACKER_LIST_SETUP();
  TRACKER_INSERT(0, tracker_0);

  auto tracker_0_worker = TrackerTest::test_worker(tracker_0);

  tracker_0_worker->set_scrapable();
  tracker_list.send_scrape(tracker_0);

  CPPUNIT_ASSERT(tracker_0_worker->trigger_failure());

  CPPUNIT_ASSERT(!tracker_0.is_requesting());
  CPPUNIT_ASSERT(!tracker_0_worker->is_open());
  CPPUNIT_ASSERT(tracker_0_worker->requesting_state() == -1);
  CPPUNIT_ASSERT(tracker_0.state().latest_event() == torrent::tracker::TrackerState::EVENT_SCRAPE);

  CPPUNIT_ASSERT(success_counter == 0 && failure_counter == 0);
  CPPUNIT_ASSERT(scrape_success_counter == 0 && scrape_failure_counter == 1);
  CPPUNIT_ASSERT(tracker_0.state().success_counter() == 0);
  CPPUNIT_ASSERT(tracker_0.state().failed_counter() == 0);
  CPPUNIT_ASSERT(tracker_0.state().scrape_counter() == 0);

  tracker_list.clear();
  std::this_thread::sleep_for(100ms);
}

bool
check_has_active_in_group(const torrent::TrackerList* tracker_list, const char* states, bool scrape) {
  int group = 0;

  while (*states != '\0') {
    bool result = scrape ?
      tracker_list->has_active_in_group(group++) :
      tracker_list->has_active_not_scrape_in_group(group++);

    if ((*states == '1' && !result) ||
        (*states == '0' && result))
      return false;

    states++;
  }

  return true;
}

void
TestTrackerList::test_has_active() {
  TRACKER_LIST_SETUP();

  TRACKER_INSERT(0, tracker_0);
  TRACKER_INSERT(0, tracker_1);
  TRACKER_INSERT(1, tracker_2);
  TRACKER_INSERT(3, tracker_3);
  TRACKER_INSERT(4, tracker_4);

  // TODO: Test scrape...
  auto tracker_0_worker = TrackerTest::test_worker(tracker_0);
  auto tracker_1_worker = TrackerTest::test_worker(tracker_1);
  auto tracker_2_worker = TrackerTest::test_worker(tracker_2);
  auto tracker_3_worker = TrackerTest::test_worker(tracker_3);

  TEST_TRACKERS_IS_BUSY_5("00000", "00000");
  CPPUNIT_ASSERT(!tracker_list.has_active());
  CPPUNIT_ASSERT(!tracker_list.has_active_not_scrape());
  CPPUNIT_ASSERT(check_has_active_in_group(&tracker_list, "000000", false));
  CPPUNIT_ASSERT(check_has_active_in_group(&tracker_list, "000000", true));

  tracker_list.send_event(tracker_list.at(0), torrent::tracker::TrackerState::EVENT_NONE);

  process_main_and_tracker(this);
  TEST_TRACKERS_IS_BUSY_5("10000", "10000");
  CPPUNIT_ASSERT( tracker_list.has_active());
  CPPUNIT_ASSERT( tracker_list.has_active_not_scrape());
  CPPUNIT_ASSERT(check_has_active_in_group(&tracker_list, "100000", false));
  CPPUNIT_ASSERT(check_has_active_in_group(&tracker_list, "100000", true));

  CPPUNIT_ASSERT(tracker_0_worker->trigger_success());
  TEST_TRACKERS_IS_BUSY_5("00000", "00000");
  CPPUNIT_ASSERT(!tracker_list.has_active());
  CPPUNIT_ASSERT(!tracker_list.has_active_not_scrape());
  CPPUNIT_ASSERT(check_has_active_in_group(&tracker_list, "000000", false));
  CPPUNIT_ASSERT(check_has_active_in_group(&tracker_list, "000000", true));

  tracker_list.send_event(tracker_list.at(1), torrent::tracker::TrackerState::EVENT_NONE);
  tracker_list.send_event(tracker_list.at(3), torrent::tracker::TrackerState::EVENT_NONE);

  process_main_and_tracker(this);
  TEST_TRACKERS_IS_BUSY_5("01010", "01010");
  CPPUNIT_ASSERT( tracker_list.has_active());
  CPPUNIT_ASSERT( tracker_list.has_active_not_scrape());
  CPPUNIT_ASSERT(check_has_active_in_group(&tracker_list, "100100", false));
  CPPUNIT_ASSERT(check_has_active_in_group(&tracker_list, "100100", true));

  tracker_2_worker->set_scrapable();
  tracker_list.send_scrape(tracker_2);

  tracker_list.send_event(tracker_list.at(1), torrent::tracker::TrackerState::EVENT_NONE);
  tracker_list.send_event(tracker_list.at(3), torrent::tracker::TrackerState::EVENT_NONE);

  process_main_and_tracker(this);
  TEST_TRACKERS_IS_BUSY_5("01110", "01110");
  CPPUNIT_ASSERT( tracker_list.has_active());
  CPPUNIT_ASSERT( tracker_list.has_active_not_scrape());
  CPPUNIT_ASSERT(check_has_active_in_group(&tracker_list, "100100", false));
  CPPUNIT_ASSERT(check_has_active_in_group(&tracker_list, "110100", true));

  CPPUNIT_ASSERT(tracker_1_worker->trigger_success());
  TEST_TRACKERS_IS_BUSY_5("00110", "00110");
  CPPUNIT_ASSERT( tracker_list.has_active());
  CPPUNIT_ASSERT( tracker_list.has_active_not_scrape());
  CPPUNIT_ASSERT(check_has_active_in_group(&tracker_list, "000100", false));
  CPPUNIT_ASSERT(check_has_active_in_group(&tracker_list, "010100", true));

  CPPUNIT_ASSERT(tracker_2_worker->trigger_scrape());
  CPPUNIT_ASSERT(tracker_3_worker->trigger_success());
  TEST_TRACKERS_IS_BUSY_5("00000", "00000");
  CPPUNIT_ASSERT(!tracker_list.has_active());
  CPPUNIT_ASSERT(!tracker_list.has_active_not_scrape());
  CPPUNIT_ASSERT(check_has_active_in_group(&tracker_list, "000000", false));
  CPPUNIT_ASSERT(check_has_active_in_group(&tracker_list, "000000", true));

  tracker_list.clear();
  std::this_thread::sleep_for(100ms);
}

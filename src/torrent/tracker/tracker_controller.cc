#include "config.h"

#include "torrent/tracker/tracker_controller.h"

#include <utility>

#include "torrent/exceptions.h"
#include "tracker/tracker_list.h"
#include "src/tracker/tracker_controller.h"

namespace torrent::tracker {

// Must be called from main thread.

bool
TrackerController::is_active() const {
  return m_ptr->is_active();
}

bool
TrackerController::is_requesting() const {
  return m_ptr->is_requesting();
}

bool
TrackerController::is_failure_mode() const {
  return m_ptr->is_failure_mode();
}

bool
TrackerController::is_promiscuous_mode() const {
  return m_ptr->is_promiscuous_mode();
}

bool
TrackerController::has_active_trackers() const {
  return m_ptr->tracker_list()->has_active();
}

bool
TrackerController::has_active_trackers_not_dht() const {
  return m_ptr->tracker_list()->has_active_not_dht();
}

bool
TrackerController::has_active_trackers_not_dht_scrape_disownable() const {
  return m_ptr->tracker_list()->has_active_not_dht_scrape_disownable();
}

bool
TrackerController::has_active_trackers_not_scrape() const {
  return m_ptr->tracker_list()->has_active_not_scrape();
}

bool
TrackerController::has_usable_trackers() const {
  return m_ptr->tracker_list()->has_usable();
}

uint32_t
TrackerController::key() const {
  return m_ptr->tracker_list()->key();
}

int32_t
TrackerController::numwant() const {
  return m_ptr->tracker_list()->numwant();
}

void
TrackerController::set_numwant(int32_t n) {
  m_ptr->tracker_list()->set_numwant(n);
}

uint32_t
TrackerController::size() const {
  return m_ptr->tracker_list()->size();
}

Tracker
TrackerController::at(uint32_t index) const {
  // TODO: This function should make it a hard exception if the index is out of range, and have a
  // different function that can return invalid trackers.

  return m_ptr->tracker_list()->at(index);
}

void
TrackerController::add_extra_tracker(uint32_t group, const std::string& url) {
  if (!m_ptr->tracker_list()->insert_url(group, url, true))
    throw input_error("could find matching tracker protocol (url:" + url + ")");
}

uint32_t
TrackerController::seconds_to_next_timeout() const {
  return m_ptr->seconds_to_next_timeout();
}

uint32_t
TrackerController::seconds_to_next_scrape() const {
  return m_ptr->seconds_to_next_scrape();
}


void
TrackerController::manual_request(bool request_now) {
  m_ptr->manual_request(request_now);
}

void
TrackerController::scrape_request(uint32_t seconds_to_request) {
  m_ptr->scrape_request(seconds_to_request);
}

void
TrackerController::cycle_group(uint32_t group) {
  m_ptr->tracker_list()->cycle_group(group);
}

// Algorithms:

Tracker
TrackerController::find_if(const std::function<bool(Tracker&)>& f) {
  for (auto& tracker : *m_ptr->tracker_list()) {
    if (f(tracker))
      return tracker;
  }

  return Tracker(std::shared_ptr<torrent::TrackerWorker>());
}

void
TrackerController::for_each(const std::function<void(Tracker&)>& f) {
  for (auto& tracker : *m_ptr->tracker_list())
    f(tracker);
}

Tracker
TrackerController::c_find_if(const std::function<bool(const Tracker&)>& f) const {
  for (auto& tracker : *m_ptr->tracker_list()) {
    if (f(tracker))
      return tracker;
  }

  return Tracker(std::shared_ptr<torrent::TrackerWorker>());
}

void
TrackerController::c_for_each(const std::function<void(const Tracker&)>& f) const {
  for (auto& tracker : *m_ptr->tracker_list())
    f(tracker);
}

// Private:

void
TrackerController::enable() {
  m_ptr->enable();
}

void
TrackerController::enable_dont_reset_stats() {
  m_ptr->enable(torrent::TrackerController::enable_dont_reset_stats);
}

void
TrackerController::disable() {
  m_ptr->disable();
}

void
TrackerController::close() {
  m_ptr->close();
}

void
TrackerController::send_start_event() {
  m_ptr->send_start_event();
}

void
TrackerController::send_stop_event() {
  m_ptr->send_stop_event();
}

void
TrackerController::send_completed_event() {
  m_ptr->send_completed_event();
}

void
TrackerController::send_update_event() {
  m_ptr->send_update_event();
}

void
TrackerController::start_requesting() {
  m_ptr->start_requesting();
}

void
TrackerController::stop_requesting() {
  m_ptr->stop_requesting();
}

} // namespace torrent::tracker

// TrackerWorker is the base class for trackers and should be thread-safe.

#ifndef LIBTORRENT_TRACKER_TRACKER_WORKER_H
#define LIBTORRENT_TRACKER_TRACKER_WORKER_H

#include <functional>
#include <iosfwd>
#include <mutex>
#include <utility>

#include "torrent/common.h"
#include "torrent/hash_string.h"
#include "torrent/tracker/tracker_state.h"

class TrackerTest;

namespace torrent {

namespace tracker {
class Manager;
}

struct TrackerInfo {
  HashString  info_hash{HashString::new_zero()};
  HashString  obfuscated_hash{HashString::new_zero()};
  HashString  info_hash_v2{HashString::new_zero()}; // Set for hybrid torrents.
  HashString  local_id{HashString::new_zero()};

  std::string url;
  uint32_t    group{};
  uint32_t    key{};
};

class TrackerWorker {
public:
  TrackerWorker(TrackerInfo info, int flags = 0);
  virtual ~TrackerWorker() noexcept(false);

  // Public members do not require locking:

  const TrackerInfo&   info() const { return m_info; }

  virtual tracker_enum type() const = 0;

  virtual void         send_event(tracker::TrackerParams params, tracker::TrackerState::event_enum state) = 0;
  virtual void         send_scrape(tracker::TrackerParams params) = 0;

protected:
  friend class TrackerList;
  friend class tracker::Tracker;
  friend class tracker::Manager;
  friend class ::TrackerTest;

  // TODO: Review if close() is ever used anymore.

  virtual void        close() = 0;
  virtual void        cleanup() = 0;

  void                lock_and_clear_stats();
  auto                lock_and_latest_event();
  void                lock_and_set_latest_event(tracker::TrackerState::event_enum new_state);

  void                lock() const                          { m_mutex.lock(); }
  auto                lock_guard() const                    { return std::scoped_lock(m_mutex); }
  void                unlock() const                        { m_mutex.unlock(); }

  static std::string  sanitize_message(const std::string& msg);

  // Protected members that require locking:

  std::string         tracker_id_safe() const;
  void                set_tracker_id_safe(const std::string& id);
  void                set_tracker_id_unsafe(const std::string& id);

  std::string         error_message_safe() const;
  std::string         warning_message_safe() const;
  void                set_error_message_unsafe(std::string msg);
  void                set_error_message_safe(std::string msg);
  void                set_warning_message_unsafe(std::string msg);
  void                set_warning_message_safe(std::string msg);

  void                mark_starting_request();

  auto&               callback_id()                         { return m_callback_id; }
  void                remove_events();

  auto&               state();
  const auto&         state() const;

  std::string         generate_error_message(int current_family, const std::string& current_msg, const std::string& last_msg);

  // Do not lock when calling these functions/slots:
  //
  // TODO: Review, these should be called locked? Yes.
  //
  // The slots should put a work order into the tracker controller thread, which will be correctly
  // ordered as it pertains to a single tracker's slot calls.

  std::function<void()>              m_slot_enabled;
  std::function<void()>              m_slot_disabled;
  std::function<void(AddressList&&)> m_slot_success;
  std::function<void(std::string)>   m_slot_failure;
  std::function<void()>              m_slot_scrape_success;
  std::function<void(std::string)>   m_slot_scrape_failure;
  std::function<void(AddressList&&)> m_slot_new_peers;

private:
  TrackerWorker(const TrackerWorker&) = delete;
  TrackerWorker& operator=(const TrackerWorker&) = delete;

  system::callback_id   m_callback_id;

  align_cacheline mutable std::mutex m_mutex;

  TrackerInfo           m_info;

  tracker::TrackerState m_state{};
  std::string           m_tracker_id;
  std::string           m_error_message;
  std::string           m_warning_message;

  align_cacheline bool  __force_new_cacheline;
};

inline void
TrackerWorker::lock_and_clear_stats() {
  auto guard = lock_guard();
  m_state.clear_stats();
  m_error_message.clear();
  m_warning_message.clear();
}

inline auto
TrackerWorker::lock_and_latest_event() {
  auto guard = lock_guard();
  return m_state.m_latest_event;
}

inline void
TrackerWorker::lock_and_set_latest_event(tracker::TrackerState::event_enum new_state) {
  auto guard = lock_guard();
  m_state.m_latest_event = new_state;
}

inline std::string
TrackerWorker::tracker_id_safe() const {
  auto guard = lock_guard();
  return m_tracker_id;
}

inline void
TrackerWorker::set_tracker_id_safe(const std::string& id) {
  auto guard = lock_guard();
  m_tracker_id = id;
}

inline void
TrackerWorker::set_tracker_id_unsafe(const std::string& id) {
  m_tracker_id = id;
}

inline std::string
TrackerWorker::error_message_safe() const {
  auto guard = lock_guard();
  return m_error_message;
}

inline std::string
TrackerWorker::warning_message_safe() const {
  auto guard = lock_guard();
  return m_warning_message;
}

inline void
TrackerWorker::set_error_message_unsafe(std::string msg) {
  m_error_message = std::move(msg);
}

inline void
TrackerWorker::set_error_message_safe(std::string msg) {
  auto guard = lock_guard();
  m_error_message = std::move(msg);
}

inline void
TrackerWorker::set_warning_message_unsafe(std::string msg) {
  m_warning_message = std::move(msg);
}

inline void
TrackerWorker::set_warning_message_safe(std::string msg) {
  auto guard = lock_guard();
  m_warning_message = std::move(msg);
}

inline auto&       TrackerWorker::state()       { return m_state; }
inline const auto& TrackerWorker::state() const { return m_state; }

} // namespace torrent

#endif // LIBTORRENT_TRACKER_TRACKER_WORKER_H

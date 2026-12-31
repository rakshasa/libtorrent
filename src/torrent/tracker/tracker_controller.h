#ifndef LIBTORRENT_TORRENT_TRACKER_CONTROLLER_H
#define LIBTORRENT_TORRENT_TRACKER_CONTROLLER_H

#include <functional>
#include <memory>
#include <torrent/common.h>
#include <torrent/types/sha1_hash.h>

namespace torrent::tracker {

class LIBTORRENT_EXPORT TrackerController {
public:
  using ptr_type          = std::shared_ptr<torrent::TrackerController>;
  using slot_string       = std::function<void(const std::string&)>;
  using slot_address_list = std::function<uint32_t(AddressList*)>;

  TrackerController() = default;
  TrackerController(const sha1_hash& info_hash, std::shared_ptr<torrent::TrackerController>&& controller);

  bool                is_valid() const  { return m_ptr != nullptr; }

  bool                is_active() const;
  bool                is_requesting() const;
  bool                is_failure_mode() const;
  bool                is_promiscuous_mode() const;

  bool                has_active_trackers() const;
  bool                has_active_trackers_not_dht() const;
  bool                has_active_trackers_not_dht_scrape_disownable() const;
  bool                has_active_trackers_not_scrape() const;
  bool                has_usable_trackers() const;

  const sha1_hash&    info_hash() const { return m_info_hash; }

  uint32_t            key() const;

  int32_t             numwant() const;
  void                set_numwant(int32_t n);

  uint32_t            size() const;
  Tracker             at(uint32_t index) const;

  void                add_extra_tracker(uint32_t group, const std::string& url);

  uint32_t            seconds_to_next_timeout() const;
  uint32_t            seconds_to_next_scrape() const;

  void                manual_request(bool request_now);
  void                scrape_request(uint32_t seconds_to_request);

  void                cycle_group(uint32_t group);

  // Algorithms:
  Tracker             find_if(const std::function<bool(Tracker&)>& f);
  void                for_each(const std::function<void(Tracker&)>& f);
  Tracker             c_find_if(const std::function<bool(const Tracker&)>& f) const;
  void                c_for_each(const std::function<void(const Tracker&)>& f) const;

  bool operator<(const TrackerController& rhs) const;

protected:
  friend class torrent::download::Download;
  friend class torrent::DownloadProtocol;
  friend class torrent::download::DownloadCore;
  friend class torrent::TrackerList;
  friend class Manager;

  torrent::TrackerController*       get()        { return m_ptr.get(); }
  const torrent::TrackerController* get() const  { return m_ptr.get(); }
  ptr_type&                         get_shared() { return m_ptr; }

  void                enable();
  void                enable_dont_reset_stats();
  void                disable();

  void                close();

  void                send_start_event();
  void                send_stop_event();
  void                send_completed_event();
  void                send_update_event();

  void                start_requesting();
  void                stop_requesting();

private:
  ptr_type            m_ptr;
  sha1_hash           m_info_hash;
};

inline
TrackerController::TrackerController(const sha1_hash& info_hash, std::shared_ptr<torrent::TrackerController>&& controller) :
  m_ptr(std::move(controller)),
  m_info_hash(info_hash) {
}

inline bool
TrackerController::operator<(const TrackerController& rhs) const {
  return this->get() < rhs.get();
}

} // namespace torrent::tracker

#endif // LIBTORRENT_TORRENT_TRACKER_CONTROLLER_H

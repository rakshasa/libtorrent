#ifndef LIBTORRENT_DOWNLOAD_STATE_H
#define LIBTORRENT_DOWNLOAD_STATE_H

#include <chrono>
#include <cstdint>
#include <functional>
#include <utility>
#include <vector>

#include <torrent/common.h>
#include <torrent/download/types.h>

namespace torrent {

class ChunkStatistics;

} // namespace torrent

namespace torrent::download {

class LIBTORRENT_EXPORT DownloadState {
public:
  DownloadState() = default;

  // Callbacks run after the transition, in registration order. Removal stops dispatch.
  void                on_open(std::function<void()> callback);
  void                on_close(std::function<void()> callback);
  void                on_start(std::function<void()> callback);
  void                on_stop(std::function<void()> callback);

  ConnectionType      connection_type() const;

  // Connected seeders, and other peers whose bitfields are in the chunk statistics.
  uint32_t            peers_complete() const;
  uint32_t            peers_accounted() const;

  uint32_t            size_pex() const;
  void                set_size_pex(uint32_t value);

  uint32_t            max_size_pex() const;
  void                set_max_size_pex(uint32_t value);

  std::chrono::seconds downloading_duration() const;
  std::chrono::seconds seeding_duration() const;
  std::chrono::seconds active_duration() const;
  std::chrono::seconds last_active_time() const;

  void                set_downloading_duration(std::chrono::seconds value);
  void                set_seeding_duration(std::chrono::seconds value);
  void                set_last_active_time(std::chrono::seconds value);

private:
  friend class torrent::ChunkStatistics;
  friend class torrent::DownloadProtocol;
  friend class Download;
  friend struct DownloadContext;

  using callback_list = std::vector<std::function<void()>>;

  DownloadState(const DownloadState&) = delete;
  DownloadState& operator=(const DownloadState&) = delete;

  void                clear_events();

  callback_list       m_event_opened;
  callback_list       m_event_closed;
  callback_list       m_event_started;
  callback_list       m_event_stopped;

  ConnectionType      m_connection_type{};

  uint32_t            m_peers_complete{};
  uint32_t            m_peers_accounted{};

  uint32_t            m_size_pex{};
  uint32_t            m_max_size_pex{8};

  std::chrono::seconds m_downloading_duration{};
  std::chrono::seconds m_seeding_duration{};
  std::chrono::seconds m_last_active_time{};
};

inline void DownloadState::on_open(std::function<void()> callback)  { m_event_opened.push_back(std::move(callback)); }
inline void DownloadState::on_close(std::function<void()> callback) { m_event_closed.push_back(std::move(callback)); }
inline void DownloadState::on_start(std::function<void()> callback) { m_event_started.push_back(std::move(callback)); }
inline void DownloadState::on_stop(std::function<void()> callback)  { m_event_stopped.push_back(std::move(callback)); }

inline ConnectionType DownloadState::connection_type() const { return m_connection_type; }

inline uint32_t DownloadState::peers_complete() const  { return m_peers_complete; }
inline uint32_t DownloadState::peers_accounted() const { return m_peers_accounted; }

inline uint32_t DownloadState::size_pex() const                 { return m_size_pex; }
inline void     DownloadState::set_size_pex(uint32_t value)     { m_size_pex = value; }
inline uint32_t DownloadState::max_size_pex() const             { return m_max_size_pex; }
inline void     DownloadState::set_max_size_pex(uint32_t value) { m_max_size_pex = value; }

inline std::chrono::seconds DownloadState::downloading_duration() const { return m_downloading_duration; }
inline std::chrono::seconds DownloadState::seeding_duration() const     { return m_seeding_duration; }
inline std::chrono::seconds DownloadState::active_duration() const      { return m_downloading_duration + m_seeding_duration; }
inline std::chrono::seconds DownloadState::last_active_time() const     { return m_last_active_time; }

inline void DownloadState::set_downloading_duration(std::chrono::seconds value) { m_downloading_duration = value; }
inline void DownloadState::set_seeding_duration(std::chrono::seconds value)     { m_seeding_duration = value; }
inline void DownloadState::set_last_active_time(std::chrono::seconds value)     { m_last_active_time = value; }

inline void
DownloadState::clear_events() {
  m_event_opened.clear();
  m_event_closed.clear();
  m_event_started.clear();
  m_event_stopped.clear();
}

} // namespace torrent::download

#endif

#ifndef LIBTORRENT_DOWNLOAD_STATE_H
#define LIBTORRENT_DOWNLOAD_STATE_H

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
};

inline void DownloadState::on_open(std::function<void()> callback)  { m_event_opened.push_back(std::move(callback)); }
inline void DownloadState::on_close(std::function<void()> callback) { m_event_closed.push_back(std::move(callback)); }
inline void DownloadState::on_start(std::function<void()> callback) { m_event_started.push_back(std::move(callback)); }
inline void DownloadState::on_stop(std::function<void()> callback)  { m_event_stopped.push_back(std::move(callback)); }

inline ConnectionType DownloadState::connection_type() const { return m_connection_type; }

inline uint32_t DownloadState::peers_complete() const  { return m_peers_complete; }
inline uint32_t DownloadState::peers_accounted() const { return m_peers_accounted; }

inline void
DownloadState::clear_events() {
  m_event_opened.clear();
  m_event_closed.clear();
  m_event_started.clear();
  m_event_stopped.clear();
}

} // namespace torrent::download

#endif

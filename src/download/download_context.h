#ifndef LIBTORRENT_DOWNLOAD_CONTEXT_H
#define LIBTORRENT_DOWNLOAD_CONTEXT_H

#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

#include "torrent/system/common.h"

namespace torrent {

class AddressList;
class ChunkHandle;
class ConnectionList;
class DownloadInfo;
class DownloadProtocol;
class PeerList;

namespace download {

struct DownloadContext {
  using callback_type      = std::function<void()>;
  using callback_uint_type = std::function<void(uint32_t)>;
  using callback_list      = std::vector<callback_type>;
  using callback_uint_list = std::vector<callback_uint_type>;

  DownloadInfo*            info{};

  std::function<void(const sockaddr*, DownloadProtocol*)> do_start_handshake;
  std::function<void(DownloadProtocol*)>                 do_stop_handshakes;
  std::function<void(const ChunkHandle&)>                do_hash_check_add;
  std::function<uint32_t(AddressList*)>                 do_add_tracker_peers;
  std::function<bool()>                                 do_want_tracker_peers;
  std::function<uint64_t()>                             get_completed_bytes;
  std::function<ConnectionList*()>                      get_connection_list;
  std::function<PeerList*()>                            get_peer_list;

  callback_uint_list       do_open;
  callback_list            do_close;
  callback_list            do_close_final;
  callback_list            do_cleanup;
  callback_uint_list       do_start;
  callback_uint_list       do_stop;
  callback_uint_list       do_tick;

  callback_list            event_opened;
  callback_list            event_closed;
  callback_list            event_started;
  callback_list            event_stopped;

  std::weak_ptr<void> lifetime() const;
  void                release_lifetime();

  static void         dispatch(callback_list callbacks, std::weak_ptr<void> lifetime);
  static void         dispatch(const callback_list& callbacks);
  static void         dispatch(const callback_uint_list& callbacks, uint32_t value);

private:
  std::shared_ptr<void> m_lifetime{std::make_shared<char>()};
};

inline std::weak_ptr<void>
DownloadContext::lifetime() const {
  return m_lifetime;
}

inline void
DownloadContext::release_lifetime() {
  m_lifetime.reset();
  event_opened.clear();
  event_closed.clear();
}

inline void
DownloadContext::dispatch(const callback_list& callbacks) {
  for (const auto& callback : callbacks)
    callback();
}

inline void
DownloadContext::dispatch(const callback_uint_list& callbacks, uint32_t value) {
  for (const auto& callback : callbacks)
    callback(value);
}

inline void
DownloadContext::dispatch(callback_list callbacks, std::weak_ptr<void> lifetime) {
  for (auto& callback : callbacks) {
    if (lifetime.expired())
      return;

    callback();
  }
}

} // namespace download
} // namespace torrent

#endif

#ifndef LIBTORRENT_DOWNLOAD_CONTEXT_H
#define LIBTORRENT_DOWNLOAD_CONTEXT_H

#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

#include "data/chunk_handle.h"
#include "torrent/system/common.h"

namespace torrent {

class DownloadMain;

namespace download {

struct DownloadContext {
  using callback_type      = std::function<void()>;
  using callback_uint_type = std::function<void(uint32_t)>;
  using callback_list      = std::vector<callback_type>;
  using callback_uint_list = std::vector<callback_uint_type>;

  std::function<void(const sockaddr*, DownloadMain*)> do_start_handshake;
  std::function<void(DownloadMain*)>                 do_stop_handshakes;
  std::function<void(ChunkHandle)>                   do_hash_check_add;

  callback_uint_list       do_open;
  callback_list            do_close;
  callback_uint_list       do_start;
  callback_list            do_stop;
  callback_uint_list       do_tick_always;
  callback_uint_list       do_tick;
  callback_uint_list       do_tick_after;

  callback_list            event_opened;
  callback_list            event_closed;
  callback_list            event_started;
  callback_list            event_stopped;

  static void         dispatch(callback_list callbacks, std::weak_ptr<void> lifetime);
  static void         dispatch(const callback_list& callbacks);
  static void         dispatch(const callback_uint_list& callbacks, uint32_t value);
};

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

#ifndef LIBTORRENT_DOWNLOAD_CONTEXT_H
#define LIBTORRENT_DOWNLOAD_CONTEXT_H

#include <functional>
#include <memory>
#include <vector>

#include "data/chunk_handle.h"

struct sockaddr;

namespace torrent {

class DownloadMain;

namespace download {

struct DownloadContext {
  using callback_type = std::function<void()>;
  using callback_list = std::vector<callback_type>;

  std::function<void(const sockaddr*, DownloadMain*)> start_handshake;
  std::function<void(DownloadMain*)>                 stop_handshakes;
  std::function<uint32_t(DownloadMain*)>             count_handshakes;
  std::function<void(ChunkHandle)>                   hash_check_add;

  std::function<void(int)> open;
  callback_type            close;

  callback_list            opened;
  callback_list            closed;

  static void         dispatch(callback_list callbacks, std::weak_ptr<void> lifetime);
};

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

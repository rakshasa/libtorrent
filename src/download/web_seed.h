#ifndef LIBTORRENT_DOWNLOAD_WEB_SEED_H
#define LIBTORRENT_DOWNLOAD_WEB_SEED_H

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>

#include "data/chunk_handle.h"
#include "net/throttle_list.h"
#include "net/throttle_node.h"
#include "torrent/bitfield.h"
#include "torrent/net/http_get.h"
#include "torrent/peer/peer_info.h"
#include "torrent/system/callbacks.h"

namespace torrent::download {

// Carries the data of one request from the net thread to the main thread. A full buffer pauses the
// request, which leaves the data with the server.
class WebSeedBuffer {
public:
  WebSeedBuffer(size_t max_size, std::function<void()> notify);

  // Called by the net thread.
  net::HttpGet::receive_result receive(const char* data, size_t size);

  // Swaps the data into an empty string. The next data to arrive is notified if there was none.
  bool                take(std::string& data, bool& was_paused);

  // Nothing is notified after this returns.
  void                close();

private:
  const size_t        m_max_size;

  std::mutex            m_mutex;
  std::function<void()> m_notify;
  std::string           m_data;
  bool                  m_notified{};
  bool                  m_paused{};
};

class WebSeed {
public:
  WebSeed(std::string url);

  const std::string   url;

  // The transfer list knows its sources by their peer info. Finished blocks keep the pointer, so the
  // web seed has to outlive the transfer list.
  PeerInfo            peer_info;

  // The pieces the server has. Files it doesn't have are removed when it says so.
  Bitfield            available;

  ThrottleNode        throttle_node{30};
  ThrottleList*       throttle_list{};

  bool                is_active{};
  bool                is_disabled{};
  bool                is_throttled{};
  uint32_t            failures{};

  std::chrono::microseconds retry_time{};

  // The run of bytes being fetched, which can span several files.
  uint64_t            position{};
  uint64_t            run_end{};

  // The request for the part of the run within one file.
  net::HttpGet                   http_get;
  std::shared_ptr<WebSeedBuffer> buffer;
  system::callback_id            callback_data{system::make_callback_id()};

  uint32_t            request_file{};
  uint64_t            request_end{};
  bool                request_closed{};
  std::string         request_error;

  std::string         received;
  size_t              received_position{};

  // Blocks are written when complete, so a request that ends early leaves none half written. Only an
  // active web seed has this, as some torrents name hundreds.
  std::unique_ptr<char[]> block_data;

  ChunkHandle         chunk;
};

} // namespace torrent::download

#endif

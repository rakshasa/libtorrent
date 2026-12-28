#ifndef LIBTORRENT_DOWNLOAD_WEB_SEED_LIST_H
#define LIBTORRENT_DOWNLOAD_WEB_SEED_LIST_H

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "torrent/system/scheduler.h"

namespace torrent {

class Bitfield;
class Block;
class DownloadProtocol;
class FileList;
class PeerInfo;

} // namespace torrent

namespace torrent::download {

class WebSeed;

// The HTTP servers a torrent names in "url-list" (BEP 19), used as sources next to the peers.
//
// A web seed reserves blocks in the transfer list as a peer does, so the two never fetch the same
// block outside of endgame, and what it wrote is hashed and blamed the same way. What differs is the
// choice of blocks. A request costs a round trip, so it asks for a long run and reserves the pieces
// one by one as the data reaches them, which leaves the rest of the run to the peers. Reaching a piece
// that a peer took ends the request.
class WebSeedList {
public:
  static constexpr uint32_t max_requests = 3;
  static constexpr size_t   max_buffered = 1 << 20;

  static constexpr std::chrono::seconds poll_interval = std::chrono::seconds(2);
  static constexpr std::chrono::seconds stall_timeout = std::chrono::seconds(30);
  static constexpr std::chrono::seconds first_retry   = std::chrono::seconds(30);
  static constexpr std::chrono::seconds last_retry    = std::chrono::hours(1);

  // The paths are the names the torrent gives its files, one per file in the file list, escaped for
  // use in an url. They are added to the urls that end with a slash.
  WebSeedList(DownloadProtocol* download, const FileList& files, std::vector<std::string> urls, std::vector<std::string> file_paths);
  ~WebSeedList();

  static bool         is_supported_url(const std::string& url);
  static std::string  escape_path_component(const std::string& name);

  const auto&         seeds() const;
  std::string         request_url(const WebSeed& seed, uint32_t file_index) const;

  std::pair<uint32_t, uint32_t> find_longest_gap(const Bitfield& available) const;

  void                start();
  void                stop();

  // Looks for work at once, e.g. after the priorities changed.
  void                wake();

  // Returns false if the peer info isn't a web seed's.
  bool                receive_corrupt(PeerInfo* peer_info);

private:
  WebSeedList(const WebSeedList&) = delete;
  WebSeedList& operator=(const WebSeedList&) = delete;

  void                update();

  bool                try_activate(WebSeed* seed);
  void                deactivate(WebSeed* seed);

  bool                find_work(WebSeed* seed);
  bool                select_run(WebSeed* seed) const;
  bool                continue_run(WebSeed* seed);
  void                end_run(WebSeed* seed);

  bool                is_free(const Block& block, bool aggressive) const;
  bool                reserve(WebSeed* seed);
  void                release_reserved(WebSeed* seed);

  void                start_request(WebSeed* seed, uint32_t file_index, uint64_t end);
  static void         close_request(WebSeed* seed);

  void                receive_data(WebSeed* seed);
  void                receive_done(WebSeed* seed);
  void                receive_failed(WebSeed* seed, const std::string& message);

  bool                process_data(WebSeed* seed);
  void                process_failure(WebSeed* seed);
  void                write(WebSeed* seed, const char* data, uint32_t size);
  void                finish_block(WebSeed* seed);

  void                catch_storage_error(const std::function<void()>& fn);

  uint32_t            block_left(uint64_t position) const;
  uint32_t            file_index_at(uint64_t position) const;

  DownloadProtocol*   m_download;
  const FileList&     m_files;

  std::vector<std::unique_ptr<WebSeed>> m_seeds;
  std::vector<std::string>              m_file_paths;

  bool                m_started{};
  uint32_t            m_active{};

  system::SchedulerEntry m_task_update;
};

inline const auto& WebSeedList::seeds() const { return m_seeds; }

} // namespace torrent::download

#endif

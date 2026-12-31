#ifndef LIBTORRENT_PROTOCOL_WEB_SEED_LIST_H
#define LIBTORRENT_PROTOCOL_WEB_SEED_LIST_H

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
class ChunkList;
class Delegator;
class FileList;
class PeerInfo;

} // namespace torrent

namespace torrent::download {

struct DownloadContext;
class WebSeed;

// BEP 19 sources share block reservations with peers. Each HTTP range extends until a peer
// takes the next piece or the file ends.
class WebSeedList {
public:
  static constexpr uint32_t max_requests = 3;
  static constexpr size_t   max_buffered = 1 << 20;

  static constexpr auto poll_interval = 2s;
  static constexpr auto stall_timeout = 30s;
  static constexpr auto first_retry   = 30s;
  static constexpr auto last_retry    = 3600s;

  WebSeedList(const FileList& files, ChunkList* chunks, Delegator* delegator,
              std::vector<std::string> urls, std::vector<std::string> file_paths);
  ~WebSeedList();

  void                register_events(DownloadContext* context);

  static bool         is_supported_url(const std::string& url);
  static std::string  escape_path_component(const std::string& name);

  const auto&         seeds() const;
  std::string         request_url(const WebSeed& seed, uint32_t file_index) const;

  std::pair<uint32_t, uint32_t> find_longest_gap(const Bitfield& available) const;

private:
  void                start();
  void                stop();
  void                wake();
  bool                receive_corrupt(PeerInfo* peer_info);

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

  DownloadContext*    m_context{};
  const FileList&     m_files;
  ChunkList*          m_chunks;
  Delegator*          m_delegator;

  std::vector<std::unique_ptr<WebSeed>> m_seeds;
  std::vector<std::string>              m_file_paths;

  bool                m_started{};
  uint32_t            m_active{};

  system::SchedulerEntry m_task_update;
};

inline const auto& WebSeedList::seeds() const { return m_seeds; }

} // namespace torrent::download

#endif

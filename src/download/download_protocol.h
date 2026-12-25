#ifndef LIBTORRENT_DOWNLOAD_PROTOCOL_H
#define LIBTORRENT_DOWNLOAD_PROTOCOL_H

#include <deque>
#include <functional>
#include <memory>
#include <utility>

#include "data/chunk_handle.h"
#include "download/delegator.h"
#include "torrent/data/file_list.h"
#include "torrent/download/group_entry.h"
#include "torrent/peer/peer_list.h"
#include "torrent/system/callbacks.h"
#include "torrent/system/scheduler.h"
#include "torrent/tracker/wrappers.h"

namespace torrent {

class ChunkList;
class ChunkSelector;
class ChunkStatistics;

class choke_group;
class ConnectionList;
namespace download { class DownloadCore; }
class HandshakeManager;
class HashQueue;
namespace data { class HashChecker; }
class DownloadInfo;
namespace download { struct DownloadContext; }
class ThrottleList;
class InitialSeeding;
class LayerRequests;
class PieceLayers;
class StallWatch;
namespace download { class PeerExchange; }

class DownloadProtocol {
public:
  using have_queue_type = std::deque<std::pair<std::chrono::microseconds, uint32_t>>;

  explicit DownloadProtocol(download::DownloadContext* context);
  ~DownloadProtocol();

  DownloadProtocol(const DownloadProtocol&) = delete;
  DownloadProtocol& operator=(const DownloadProtocol&) = delete;

  void                post_initialize();

  void                open(int flags);
  void                close();

  void                start(int flags);
  void                stop();

  class choke_group*       choke_group()                           { return m_choke_group; }
  void                     set_choke_group(class choke_group* grp) { m_choke_group = grp; }

  tracker::TrackerControllerWrapper tracker_controller()           { return m_tracker_controller; }
  TrackerList*                      tracker_list();

  DownloadInfo*       info();

  // Only retrieve writable chunks when the download is active.
  ChunkList*          chunk_list();
  ChunkSelector*      chunk_selector();
  ChunkStatistics*    chunk_statistics();

  Delegator*          delegator()                                { return &m_delegator; }

  have_queue_type*    have_queue()                               { return &m_have_queue; }

  InitialSeeding*     initial_seeding()                          { return m_initial_seeding.get(); }
  void                initial_seeding_done(PeerConnectionBase* pcb);

  int                 connection_type() const;
  void                set_connection_type(int type);

  ConnectionList*     connection_list();
  FileList*           file_list()                                { return &m_file_list; }

  // Set for BEP 52 torrents.
  PieceLayers*        piece_layers()                             { return m_piece_layers.get(); }
  void                set_piece_layers(std::unique_ptr<PieceLayers> layers);

  // Set when some of the piece layers must be fetched from peers.
  LayerRequests*      layer_requests()                           { return m_layer_requests.get(); }
  void                send_layer_requests();

  PeerList*           peer_list()                                { return &m_peer_list; }
  auto*               peer_exchange();

  ThrottleList*       upload_throttle()                          { return m_upload_throttle; }
  void                set_upload_throttle(ThrottleList* t)       { m_upload_throttle = t; }

  ThrottleList*       download_throttle()                        { return m_download_throttle; }
  void                set_download_throttle(ThrottleList* t)     { m_download_throttle = t; }

  group_entry*        up_group_entry()                           { return &m_up_group_entry; }
  group_entry*        down_group_entry()                         { return &m_down_group_entry; }

  void                set_metadata_size(size_t s);

  void                add_peer(const sockaddr* sa);

  void                receive_connect_peers();

  // A download that is not done and holds ConnectionList::min_size() connections or more no longer dials (see
  // receive_connect_peers). A connection to a peer that kept it waiting closes itself on the keepalive pass, so the
  // slot goes to a peer it can dial: after idle_peer_timeout, or idle_peer_timeout_stalled while the download is
  // stalled. See protocol::StateDown::update_idle_time and PeerList::idle_refuse_seconds.
  static constexpr std::chrono::seconds idle_peer_timeout         = 5min;
  static constexpr std::chrono::seconds idle_peer_timeout_stalled = 90s;

  void                update_idle_peers();
  void                stop_stall_watch();

  void                receive_chunk_done(unsigned int index);
  void                receive_initial_hash(data::HashChecker* hash_checker, HashQueue* hash_queue);
  void                receive_chunk_hash_done(const ChunkHandle& handle, bool matches);
  void                receive_chunk_hash_succeeded(const ChunkHandle& handle);
  void                receive_corrupt_chunk(PeerInfo* peerInfo);
  void                receive_update_priorities();
  void                receive_piece_layer(uint32_t first_chunk, uint32_t last_chunk);

  void                receive_storage_error(const std::string& str);
  void                receive_tracker_success();
  void                receive_tracker_request();

  void                update_endgame();

  auto&               callback_disconnect_peers() { return m_callback_disconnect_peers; }

private:
  void                request_missing_layers();

  download::DownloadContext* m_context;

  std::unique_ptr<DownloadInfo> m_info;

  tracker::TrackerControllerWrapper m_tracker_controller;
  std::unique_ptr<TrackerList>      m_tracker_list;

  class choke_group*  m_choke_group{};

  group_entry         m_up_group_entry;
  group_entry         m_down_group_entry;

  FileList                         m_file_list;
  std::unique_ptr<PieceLayers>     m_piece_layers;
  std::unique_ptr<LayerRequests>   m_layer_requests;
  std::unique_ptr<ChunkList>       m_chunk_list;
  std::unique_ptr<ChunkSelector>   m_chunk_selector;
  std::unique_ptr<ChunkStatistics> m_chunk_statistics;

  Delegator           m_delegator;
  have_queue_type     m_have_queue;
  std::unique_ptr<InitialSeeding> m_initial_seeding;
  std::unique_ptr<StallWatch>     m_stall_watch;

  int                 m_connection_type{};
  std::unique_ptr<ConnectionList> m_connection_list;
  PeerList            m_peer_list;

  std::unique_ptr<download::PeerExchange> m_peer_exchange;

  ThrottleList*       m_upload_throttle{};
  ThrottleList*       m_download_throttle{};

  system::callback_id        m_callback_download_done{system::make_callback_id()};
  system::callback_id        m_callback_partial_state{system::make_callback_id()};
  system::callback_id        m_callback_disconnect_peers{system::make_callback_id()};

  system::SchedulerEntry     m_task_tracker_request;
};

inline TrackerList*            DownloadProtocol::tracker_list()     { return m_tracker_list.get(); }
inline DownloadInfo*           DownloadProtocol::info()             { return m_info.get(); }
inline ChunkList*              DownloadProtocol::chunk_list()       { return m_chunk_list.get(); }
inline ChunkSelector*          DownloadProtocol::chunk_selector()   { return m_chunk_selector.get(); }
inline ChunkStatistics*        DownloadProtocol::chunk_statistics() { return m_chunk_statistics.get(); }
inline ConnectionList*         DownloadProtocol::connection_list()  { return m_connection_list.get(); }
inline int                     DownloadProtocol::connection_type() const { return m_connection_type; }
inline auto*                   DownloadProtocol::peer_exchange()    { return m_peer_exchange.get(); }

} // namespace torrent

#endif

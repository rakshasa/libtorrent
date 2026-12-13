#ifndef LIBTORRENT_DOWNLOAD_MAIN_H
#define LIBTORRENT_DOWNLOAD_MAIN_H

#include <deque>
#include <functional>
#include <memory>
#include <utility>

#include "data/chunk_handle.h"
#include "download/delegator.h"
#include "torrent/data/file_list.h"
#include "torrent/download/group_entry.h"
#include "torrent/peer/peer_list.h"
#include "torrent/system/scheduler.h"
#include "torrent/tracker/wrappers.h"

namespace torrent {

class ChunkList;
class ChunkSelector;
class ChunkStatistics;

class choke_group;
class ConnectionList;
class DownloadWrapper;
class HandshakeManager;
class DownloadInfo;
class ThrottleList;
class InitialSeeding;
class StallWatch;
namespace download { class PeerExchange; }

class DownloadMain {
public:
  using have_queue_type = std::deque<std::pair<std::chrono::microseconds, uint32_t>>;

  DownloadMain();
  ~DownloadMain();

  DownloadMain(const DownloadMain&) = delete;
  DownloadMain& operator=(const DownloadMain&) = delete;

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

  have_queue_type*    have_queue()                               { return &m_haveQueue; }

  InitialSeeding*     initial_seeding()                          { return m_initial_seeding.get(); }
  bool                start_initial_seeding();
  void                initial_seeding_done(PeerConnectionBase* pcb);

  ConnectionList*     connection_list();
  FileList*           file_list()                                { return &m_fileList; }
  PeerList*           peer_list()                                { return &m_peerList; }
  download::PeerExchange* pex();

  ThrottleList*       upload_throttle()                          { return m_upload_throttle; }
  void                set_upload_throttle(ThrottleList* t)       { m_upload_throttle = t; }

  ThrottleList*       download_throttle()                        { return m_download_throttle; }
  void                set_download_throttle(ThrottleList* t)     { m_download_throttle = t; }

  group_entry*        up_group_entry()                           { return &m_up_group_entry; }
  group_entry*        down_group_entry()                         { return &m_down_group_entry; }

  void                set_metadata_size(size_t s);

  using slot_count_handshakes_type = std::function<uint32_t(DownloadMain*)>;
  using slot_hash_check_add_type   = std::function<void(ChunkHandle)>;

  using slot_start_handshake_type = std::function<void(const sockaddr*, DownloadMain*)>;
  using slot_stop_handshakes_type = std::function<void(DownloadMain*)>;

  void                slot_start_handshake(slot_start_handshake_type s)   { m_slot_start_handshake = std::move(s); }
  void                slot_stop_handshakes(slot_stop_handshakes_type s)   { m_slot_stop_handshakes = std::move(s); }
  void                slot_count_handshakes(slot_count_handshakes_type s) { m_slot_count_handshakes = std::move(s); }
  void                slot_hash_check_add(slot_hash_check_add_type s)     { m_slot_hash_check_add = std::move(s); }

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
  void                receive_corrupt_chunk(PeerInfo* peerInfo);

  void                receive_tracker_success();
  void                receive_tracker_request();

  void                update_endgame();

  auto&               delay_download_done()       { return m_delay_download_done; }
  auto&               delay_partially_done()      { return m_delay_partially_done; }
  auto&               delay_partially_restarted() { return m_delay_partially_restarted; }

  auto&               delay_disconnect_peers()    { return m_delay_disconnect_peers; }

private:
  std::unique_ptr<DownloadInfo> m_info;

  tracker::TrackerControllerWrapper m_tracker_controller;
  std::unique_ptr<TrackerList>      m_tracker_list;

  class choke_group*  m_choke_group{};

  group_entry         m_up_group_entry;
  group_entry         m_down_group_entry;

  FileList                         m_fileList;
  std::unique_ptr<ChunkList>       m_chunkList;
  std::unique_ptr<ChunkSelector>   m_chunkSelector;
  std::unique_ptr<ChunkStatistics> m_chunkStatistics;

  Delegator           m_delegator;
  have_queue_type     m_haveQueue;
  std::unique_ptr<InitialSeeding> m_initial_seeding;
  std::unique_ptr<StallWatch>     m_stall_watch;

  std::unique_ptr<ConnectionList> m_connectionList;
  PeerList            m_peerList;

  std::unique_ptr<download::PeerExchange> m_pex;

  ThrottleList*       m_upload_throttle{};
  ThrottleList*       m_download_throttle{};

  slot_start_handshake_type  m_slot_start_handshake;
  slot_stop_handshakes_type  m_slot_stop_handshakes;

  slot_count_handshakes_type m_slot_count_handshakes;
  slot_hash_check_add_type   m_slot_hash_check_add;

  system::SchedulerEntry     m_delay_download_done;
  system::SchedulerEntry     m_delay_partially_done;
  system::SchedulerEntry     m_delay_partially_restarted;

  system::SchedulerEntry     m_delay_disconnect_peers;
  system::SchedulerEntry     m_task_tracker_request;
};

inline TrackerList*            DownloadMain::tracker_list()     { return m_tracker_list.get(); }
inline DownloadInfo*           DownloadMain::info()             { return m_info.get(); }
inline ChunkList*              DownloadMain::chunk_list()       { return m_chunkList.get(); }
inline ChunkSelector*          DownloadMain::chunk_selector()   { return m_chunkSelector.get(); }
inline ChunkStatistics*        DownloadMain::chunk_statistics() { return m_chunkStatistics.get(); }
inline ConnectionList*         DownloadMain::connection_list()  { return m_connectionList.get(); }
inline download::PeerExchange* DownloadMain::pex()              { return m_pex.get(); }

} // namespace torrent

#endif

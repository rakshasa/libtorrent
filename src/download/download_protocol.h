#ifndef LIBTORRENT_DOWNLOAD_PROTOCOL_H
#define LIBTORRENT_DOWNLOAD_PROTOCOL_H

#include <deque>
#include <functional>
#include <memory>
#include <utility>

#include "data/chunk_handle.h"
#include "download/delegator.h"
#include "download/download_context.h"
#include "torrent/data/download_data.h"
#include "torrent/download/group_entry.h"
#include "torrent/peer/peer_list.h"
#include "torrent/system/callbacks.h"
#include "torrent/tracker/tracker_controller.h"
#include "tracker/tracker_list.h"

namespace torrent {

class EncryptionInfo;
class HashQueue;
class InitialSeeding;
class PeerConnectionBase;
class ProtocolExtension;
class StallWatch;
class ThrottleList;

namespace data {
class HashChecker;
}

namespace download {
class LayerRequests;
class PeerExchange;
}

class DownloadProtocol {
public:
  using have_queue_type = std::deque<std::pair<std::chrono::microseconds, uint32_t>>;

  DownloadProtocol(download::DownloadContext* context, DownloadData* data, ChunkList* chunks);
  ~DownloadProtocol();

  void                register_events(FileList& files);

  void                open(int flags, FileList& files);
  void                close(FileList& files);

  void                start(int flags, FileList& files);
  void                stop();

  auto*               choke_group();
  void                set_choke_group(class choke_group* grp);

  auto                tracker_controller();
  auto*               tracker_list();

  auto*               context();
  auto*               info();

  // Only retrieve writable chunks when the download is active.
  auto*               chunk_list();
  auto*               chunk_selector();
  auto*               chunk_statistics();

  auto*               delegator();

  auto*               have_queue();

  auto*               initial_seeding();
  void                initial_seeding_done(PeerConnectionBase* pcb);

  auto                connection_type() const;
  void                set_connection_type(int type);

  auto*               connection_list();
  auto*               peer_list();
  auto*               peer_exchange();

  auto*               layer_requests();
  void                send_layer_requests();

  auto*               bitfield() const;
  auto                is_done() const;
  auto                is_valid_piece(const Piece& piece) const;

  auto                chunk_size() const;
  auto                chunk_index_size(uint32_t index) const;
  auto                completed_chunks() const;
  auto                size_chunks() const;
  auto                size_bytes() const;

  auto*               upload_throttle();
  void                set_upload_throttle(ThrottleList* t);

  auto*               download_throttle();
  void                set_download_throttle(ThrottleList* t);

  auto*               up_group_entry();
  auto*               down_group_entry();

  void                add_peer(const sockaddr* sa);
  bool                peer_connected(PeerConnectionBase* peer, PeerInfo* peer_info, int fd, Bitfield* bitfield,
                                     EncryptionInfo* encryption_info, ProtocolExtension* extensions);
  void                peer_disconnected(PeerConnectionBase* peer, int flags);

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
  void                receive_initial_hash(data::HashChecker* hash_checker, HashQueue* hash_queue, FileList& files);
  void                receive_chunk_hash_done(const ChunkHandle& handle, bool matches, FileList& files);
  void                receive_chunk_hash_succeeded(const ChunkHandle& handle, FileList& files);
  void                receive_corrupt_chunk(PeerInfo* peerInfo);
  void                receive_update_priorities(FileList& files);

  void                receive_storage_error(const std::string& str);

  void                update_endgame();

  auto&               callback_disconnect_peers();

private:
  DownloadProtocol(const DownloadProtocol&) = delete;
  DownloadProtocol& operator=(const DownloadProtocol&) = delete;

  void                request_missing_layers();
  void                receive_piece_layer(uint32_t first_chunk, uint32_t last_chunk);

  download::DownloadContext* m_context;

  std::unique_ptr<DownloadInfo> m_info;

  std::unique_ptr<TrackerList>      m_tracker_list;

  class choke_group*  m_choke_group{};

  group_entry         m_up_group_entry;
  group_entry         m_down_group_entry;

  DownloadData*                    m_data;
  ChunkList*                       m_chunk_list;
  std::unique_ptr<ChunkSelector>   m_chunk_selector;
  std::unique_ptr<ChunkStatistics> m_chunk_statistics;

  std::unique_ptr<download::LayerRequests> m_layer_requests;

  Delegator           m_delegator;
  have_queue_type     m_have_queue;
  std::unique_ptr<InitialSeeding> m_initial_seeding;
  std::unique_ptr<StallWatch>     m_stall_watch;

  int                 m_connection_type{};
  std::unique_ptr<ConnectionList> m_connection_list;
  std::unique_ptr<PeerList> m_peer_list;

  std::unique_ptr<download::PeerExchange> m_peer_exchange;

  ThrottleList*       m_upload_throttle{};
  ThrottleList*       m_download_throttle{};

  system::callback_id        m_callback_download_done{system::make_callback_id()};
  system::callback_id        m_callback_partial_state{system::make_callback_id()};
  system::callback_id        m_callback_disconnect_peers{system::make_callback_id()};
};

inline auto* DownloadProtocol::choke_group()                           { return m_choke_group; }
inline void  DownloadProtocol::set_choke_group(class choke_group* grp) { m_choke_group = grp; }

inline auto  DownloadProtocol::tracker_controller() { return m_tracker_list->controller(); }
inline auto* DownloadProtocol::tracker_list()       { return m_tracker_list.get(); }

inline auto* DownloadProtocol::context() { return m_context; }
inline auto* DownloadProtocol::info()    { return m_info.get(); }

inline auto* DownloadProtocol::chunk_list()       { return m_chunk_list; }
inline auto* DownloadProtocol::chunk_selector()   { return m_chunk_selector.get(); }
inline auto* DownloadProtocol::chunk_statistics() { return m_chunk_statistics.get(); }
inline auto* DownloadProtocol::delegator()        { return &m_delegator; }

inline auto* DownloadProtocol::have_queue()            { return &m_have_queue; }
inline auto* DownloadProtocol::initial_seeding()       { return m_initial_seeding.get(); }
inline auto  DownloadProtocol::connection_type() const { return m_connection_type; }

inline auto* DownloadProtocol::connection_list() { return m_connection_list.get(); }
inline auto* DownloadProtocol::peer_list()       { return m_peer_list.get(); }
inline auto* DownloadProtocol::layer_requests()   { return m_layer_requests.get(); }
inline auto* DownloadProtocol::peer_exchange()   { return m_peer_exchange.get(); }

inline auto* DownloadProtocol::bitfield() const { return m_data->completed_bitfield(); }

inline auto DownloadProtocol::chunk_size() const                     { return m_context->get_chunk_size(); }
inline auto DownloadProtocol::chunk_index_size(uint32_t index) const { return m_context->get_chunk_index_size(index); }
inline auto DownloadProtocol::completed_chunks() const               { return bitfield()->size_set(); }
inline auto DownloadProtocol::size_chunks() const                    { return bitfield()->size_bits(); }
inline auto DownloadProtocol::size_bytes() const                     { return m_context->get_size_bytes(); }

inline auto DownloadProtocol::is_done() const                          { return completed_chunks() == size_chunks(); }
inline auto DownloadProtocol::is_valid_piece(const Piece& piece) const { return m_context->do_is_valid_piece(piece); }

inline auto* DownloadProtocol::upload_throttle()                      { return m_upload_throttle; }
inline void  DownloadProtocol::set_upload_throttle(ThrottleList* t)   { m_upload_throttle = t; }
inline auto* DownloadProtocol::download_throttle()                    { return m_download_throttle; }
inline void  DownloadProtocol::set_download_throttle(ThrottleList* t) { m_download_throttle = t; }

inline auto* DownloadProtocol::up_group_entry()   { return &m_up_group_entry; }
inline auto* DownloadProtocol::down_group_entry() { return &m_down_group_entry; }

inline auto& DownloadProtocol::callback_disconnect_peers() { return m_callback_disconnect_peers; }

} // namespace torrent

#endif

#ifndef LIBTORRENT_PEER_LIST_H
#define LIBTORRENT_PEER_LIST_H

#include <map>
#include <memory>
#include <torrent/common.h>
#include <torrent/ext/extents.h>
#include <torrent/net/socket_address_key.h>

namespace torrent {

class DownloadInfo;
namespace download { struct DownloadContext; }
class ProtocolExtension;
class raw_string;

using ipv4_table = ext::extents<uint32_t, int>;

class LIBTORRENT_EXPORT PeerList : private std::multimap<socket_address_key, std::unique_ptr<PeerInfo>> {
public:
  friend class download::DownloadCore;
  friend class Handshake;
  friend class HandshakeManager;
  friend class ConnectionList;

  using base_type  = std::multimap<socket_address_key, std::unique_ptr<PeerInfo>>;
  using range_type = std::pair<base_type::iterator, base_type::iterator>;

  using base_type::value_type;
  using base_type::reference;
  using base_type::difference_type;

  using base_type::iterator;
  using base_type::reverse_iterator;
  using base_type::const_iterator;
  using base_type::const_reverse_iterator;

  using base_type::size;
  using base_type::empty;

  static constexpr int address_available       = (1 << 0);

  static constexpr int connect_incoming        = (1 << 0);
  static constexpr int connect_keep_handshakes = (1 << 1);
  static constexpr int connect_filter_recent   = (1 << 2);

  // Make sure any change here match ConnectionList's flags.
  static constexpr int disconnect_available    = (1 << 0);
  static constexpr int disconnect_quick        = (1 << 1);
  static constexpr int disconnect_unwanted     = (1 << 2);
  static constexpr int disconnect_set_time     = (1 << 3);
  static constexpr int disconnect_idle         = (1 << 4);

  // A peer whose connection closed as idle (DownloadInfo::peer_idle_timeout) is refused, incoming and outgoing, for
  // this long after the drop, so it cannot take the freed slot straight back.
  static constexpr uint32_t idle_refuse_seconds = 30 * 60;

  // disconnect_available puts the peer's address, on its listen port, back on the list to dial (ConnectionList::erase
  // asks for it only when a connection that worked closed while the download downloads). Not for a peer that sent
  // a bad piece or is banned, an unwanted one, nor one without a listen port, and at most once every redial_interval
  // seconds for a peer.
  static constexpr uint32_t redial_interval    = 300;

  static constexpr int cull_old                = (1 << 0);
  static constexpr int cull_keep_interesting   = (1 << 1);

  PeerList();
  PeerList(download::DownloadContext* context, DownloadInfo* info);
  ~PeerList();

  PeerInfo*           insert_address(const sockaddr* address, int flags);

  // This will be used internally only for the moment.
  uint32_t            insert_available(const void* al) LIBTORRENT_NO_EXPORT;

  static ipv4_table*  ipv4_filter()     { return &m_ipv4_table; }

  const auto&         available_list()  { return m_available_list; }
  uint32_t            available_list_size() const;

  uint32_t            cull_peers(int flags);

  const_iterator         begin() const  { return base_type::begin(); }
  const_iterator         end() const    { return base_type::end(); }
  const_reverse_iterator rbegin() const { return base_type::rbegin(); }
  const_reverse_iterator rend() const   { return base_type::rend(); }

protected:
  friend class torrent::ProtocolExtension;

  void                set_info(DownloadInfo* info) LIBTORRENT_NO_EXPORT;

  // Insert, or find a PeerInfo with socket address 'sa'. Returns end
  // if no more connections are allowed from that host.
  //
  // Several clients may share an address, so an incoming peer is told apart by its id, 20 bytes at 'peer_id'.
  PeerInfo*           connected(const sockaddr* sa, int flags, const char* peer_id = nullptr) LIBTORRENT_NO_EXPORT;

  void                disconnected(PeerInfo* p, int flags) LIBTORRENT_NO_EXPORT;
  iterator            disconnected(iterator itr, int flags) LIBTORRENT_NO_EXPORT;

  uint32_t            insert_pex_list(const raw_string& pex_list) LIBTORRENT_NO_EXPORT;
  uint32_t            insert_pex_list6(const raw_string& pex_list) LIBTORRENT_NO_EXPORT;

private:
  PeerList(const PeerList&) = delete;
  PeerList& operator=(const PeerList&) = delete;

  static iterator     find_disconnected(range_type range, const char* peer_id) LIBTORRENT_NO_EXPORT;
  void                queue_redial(PeerInfo* peer_info) LIBTORRENT_NO_EXPORT;

  static ipv4_table   m_ipv4_table;

  DownloadInfo*                  m_info;
  std::unique_ptr<AvailableList> m_available_list;
};

} // namespace torrent

#endif

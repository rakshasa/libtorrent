#ifndef LIBTORRENT_DOWNLOAD_PEER_EXCHANGE_H
#define LIBTORRENT_DOWNLOAD_PEER_EXCHANGE_H

#include <vector>

#include "net/address_list.h"
#include "net/data_buffer.h"

namespace torrent {

class ConnectionList;
class DownloadInfo;
class PeerList;

namespace download {

struct DownloadContext;

class PeerExchange {
public:
  using pex_list = std::vector<SocketAddressCompact>;

  PeerExchange(DownloadContext* context, DownloadInfo* info, ConnectionList* connection_list, PeerList* peer_list);
  ~PeerExchange();

  PeerExchange(const PeerExchange&) = delete;
  PeerExchange& operator=(const PeerExchange&) = delete;

  DataBuffer          message(bool initial) const;
  bool                want_message() const;
  void                receive_tick();

private:
  void                exchange();
  int                 update_state();
  void                update_messages(pex_list current);

  DownloadContext*    m_context;
  DownloadInfo*       m_info;
  ConnectionList*     m_connection_list;
  PeerList*           m_peer_list;

  pex_list            m_peers;

  DataBuffer          m_delta;
  DataBuffer          m_initial;
};

inline DataBuffer PeerExchange::message(bool initial) const { return (initial ? m_initial : m_delta).clone(); }

} // namespace download

} // namespace torrent

#endif

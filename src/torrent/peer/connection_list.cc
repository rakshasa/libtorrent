#include "config.h"

#include "torrent/peer/connection_list.h"

#include <algorithm>

#include "download/download_context.h"
#include "download/download_main.h"
#include "net/address_list.h"
#include "protocol/peer_connection_base.h"
#include "torrent/exceptions.h"
#include "torrent/data/file_list.h"
#include "torrent/download_info.h"
#include "torrent/download/choke_group.h"
#include "torrent/download/choke_queue.h"
#include "torrent/net/socket_address.h"
#include "torrent/peer/peer.h"
#include "torrent/peer/peer_info.h"
#include "torrent/utils/functional.h"

// When a peer is connected it should be removed from the list of
// available peers.
//
// When a peer is disconnected the torrent should rebalance the choked
// peers and connect to new ones if possible.

namespace torrent {

ConnectionList::ConnectionList(DownloadMain* download) :
    m_download(download) {
}

ConnectionList::ConnectionList(DownloadMain* download, download::DownloadContext* context) :
    ConnectionList(download) {
  m_context = context;
}

void
ConnectionList::register_events() {
  m_context->do_tick.emplace_back([this](uint32_t ticks) {
      if (m_download->info()->is_open())
        receive_tick(ticks);
    });
}

void
ConnectionList::receive_tick(uint32_t ticks) {
  if (ticks % 4 != 0)
    return;

  for (auto itr = begin(); itr != end();) {
    int flags = (*itr)->m_ptr()->receive_keepalive();

    if (flags != 0) {
      itr = erase(itr, flags);
      continue;
    }

    itr++;
  }
}

void
ConnectionList::clear() {
  for (const auto& peer : *this) {
    delete peer->m_ptr();
  }
  base_type::clear();
  m_changeCounter++;

  m_disconnectQueue.clear();
}

bool
ConnectionList::want_connection([[maybe_unused]] PeerInfo* p, Bitfield* bitfield) {
  if (m_download->file_list()->is_done() || m_download->initial_seeding() != NULL)
    return !bitfield->is_all_set();

  if (!m_download->info()->is_accepting_seeders())
    return !bitfield->is_all_set();

  return true;
}

PeerConnectionBase*
ConnectionList::insert(PeerInfo* peerInfo, int fd, Bitfield* bitfield, EncryptionInfo* encryptionInfo, ProtocolExtension* extensions) {
  if (size() >= m_maxSize)
    return NULL;

  PeerConnectionBase* peerConnection = m_slotNewConnection(encryptionInfo->is_encrypted());

  if (peerConnection == NULL || bitfield == NULL)
    throw internal_error("ConnectionList::insert(...) received a NULL pointer.");

  peerInfo->set_connection(peerConnection);
  peerInfo->set_last_connection(this_thread::cached_seconds().count());

  peerConnection->initialize(m_download, peerInfo, fd, bitfield, encryptionInfo, extensions);

  if (peerConnection->file_descriptor() == -1) {
    peerInfo->set_connection(NULL);
    delete peerConnection;
    return NULL;
  }

  base_type::push_back(peerConnection);
  m_changeCounter++;

  m_download->info()->change_flags(DownloadInfo::flag_accepting_new_peers, size() < m_maxSize);

  utils::slot_list_call(m_signalConnected, peerConnection);

  return peerConnection;
}

ConnectionList::iterator
ConnectionList::erase(iterator pos, int flags) {
  if (pos < begin() || pos >= end())
    throw internal_error("ConnectionList::erase(...) iterator out or range.");

  if (flags & disconnect_delayed) {
    m_disconnectQueue.push_back((*pos)->id());

    this_thread::scheduler()->update_wait_for(&m_download->delay_disconnect_peers(), 0us);
    return pos;
  }

  PeerConnectionBase* peerConnection = (*pos)->m_ptr();

  auto info        = m_download->info();
  bool downloading = info->is_active() && !info->is_meta_download() && !m_download->file_list()->is_done();
  bool redial      = redial_wanted(flags, downloading, peerConnection->peer_info()->is_incoming(),
                                   peerConnection->c_peer_chunks()->download_throttle()->rate()->total());

  // The connection must be erased from the list before the signal is
  // emited otherwise some listeners might do stuff with the
  // assumption that the connection will remain in the list.
  *pos = base_type::back();
  base_type::pop_back();
  m_changeCounter++;

  m_download->info()->change_flags(DownloadInfo::flag_accepting_new_peers, size() < m_maxSize);

  utils::slot_list_call(m_signalDisconnected, peerConnection);

  // Before of after the signal?
  peerConnection->cleanup();
  peerConnection->mutable_peer_info()->set_connection(NULL);

  m_download->peer_list()->disconnected(peerConnection->mutable_peer_info(),
                                        PeerList::disconnect_set_time | (redial ? PeerList::disconnect_available : 0) |
                                        ((flags & disconnect_idle) ? PeerList::disconnect_idle : 0));

  // Delete after the signal to ensure the address of 'v' doesn't get
  // allocated for a different PCB in the signal.
  delete peerConnection;
  return pos;
}

bool
ConnectionList::redial_wanted(int flags, bool downloading, bool incoming, uint64_t received) {
  if (!(flags & disconnect_available) || (flags & disconnect_unwanted))
    return false;

  return downloading && (!incoming || received != 0);
}

void
ConnectionList::erase(Peer* p, int flags) {
  erase(std::find(begin(), end(), p), flags);
}

void
ConnectionList::erase(PeerInfo* peerInfo, int flags) {
  auto itr = std::find(begin(), end(), peerInfo->connection());

  if (itr == end())
    return;

  erase(itr, flags);
}

void
ConnectionList::erase_remaining(iterator pos, int flags) {
  flags |= disconnect_quick;

  // Need to do it one connection at the time to ensure that when the
  // signal is emited everything is in a valid state.
  while (pos != end())
    erase(--end(), flags);

  m_download->info()->change_flags(DownloadInfo::flag_accepting_new_peers, size() < m_maxSize);
}

void
ConnectionList::erase_seeders() {
  auto pos = std::partition(begin(), end(), [](Peer* p) { return p->c_ptr()->is_not_seeder(); });
  m_changeCounter++;

  erase_remaining(pos, disconnect_unwanted);
}

void
ConnectionList::disconnect_queued() {
  for (const auto& queue : m_disconnectQueue) {
    auto conn_itr = find(queue.c_str());

    if (conn_itr != end())
      erase(conn_itr, 0);
  }

  m_disconnectQueue.clear();
}

struct connection_list_less {
  bool operator () (const Peer* p1, const Peer* p2) const {
    return sa_less(p1->peer_info()->socket_address(), p2->peer_info()->socket_address());
  }

  bool operator () (const sa_inet_union& sa, const Peer* p2) const {
    return sa_less(&sa.sa, p2->peer_info()->socket_address());
  }

  bool operator () (const Peer* p1, const sa_inet_union& sa) const {
    return sa_less(p1->peer_info()->socket_address(), &sa.sa);
  }
};

ConnectionList::iterator
ConnectionList::find(const char* id) {
  return std::find_if(begin(), end(), [id](Peer* p) {
      return *HashString::cast_from(id) == p->m_ptr()->peer_info()->id();
    });
}

ConnectionList::iterator
ConnectionList::find(const sockaddr* sa) {
  return std::find_if(begin(), end(), [sa](Peer* p) {
      return sa_equal(p->m_ptr()->peer_info()->socket_address(), sa);
    });
}

void
ConnectionList::set_difference(AddressList* l) {
  std::sort(begin(), end(), connection_list_less());
  m_changeCounter++;

  l->erase(std::set_difference(l->begin(), l->end(), begin(), end(), l->begin(), connection_list_less()),
           l->end());
}

void
ConnectionList::set_min_size(size_type v) {
  if (v > (1 << 16))
    throw input_error("Min peer connections must be between 0 and 2^16.");

  m_minSize = v;
}

void
ConnectionList::set_max_size(size_type v) {
  if (v > (1 << 16))
    throw input_error("Max peer connections must be between 0 and 2^16.");

  if (v == 0)
    v = choke_queue::unlimited;

  m_maxSize = v;
  m_download->info()->change_flags(DownloadInfo::flag_accepting_new_peers, size() < m_maxSize);
  //m_download->choke_group()->up_queue()->balance();
}

} // namespace torrent

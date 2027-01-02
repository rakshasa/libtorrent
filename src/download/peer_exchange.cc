#include "config.h"

#include "download/peer_exchange.h"

#include <algorithm>
#include <cstring>
#include <iterator>
#include <utility>

#include "download/available_list.h"
#include "download/download_context.h"
#include "protocol/extensions.h"
#include "protocol/peer_connection_base.h"
#include "torrent/download_info.h"
#include "torrent/exceptions.h"
#include "torrent/peer/connection_list.h"
#include "torrent/peer/peer.h"
#include "torrent/peer/peer_info.h"
#include "torrent/peer/peer_list.h"

namespace torrent::download {

PeerExchange::PeerExchange(DownloadContext* context, DownloadInfo* info, ConnectionList* connection_list, PeerList* peer_list)
  : m_context(context),
    m_info(info),
    m_connection_list(connection_list),
    m_peer_list(peer_list) {
  context->do_tick.emplace_back([this](uint32_t ticks) {
      if (ticks % 4 == 0 && m_info->is_active())
        receive_tick();
    });
}

PeerExchange::~PeerExchange() {
  m_delta.clear();
  m_initial.clear();
}

bool
PeerExchange::want_message() const {
  return m_info->is_pex_active() && m_peer_list->available_list()->want_more();
}

void
PeerExchange::receive_tick() {
  if (m_info->is_pex_enabled()) {
    exchange();
    return;
  }

  if (!m_info->is_pex_active())
    return;

  m_info->unset_flags(DownloadInfo::flag_pex_active);

  for (auto& connection : *m_connection_list)
    connection->m_ptr()->set_peer_exchange(false);
}

int
PeerExchange::update_state() {
  if (!m_info->is_pex_active() &&
      m_connection_list->size() < m_connection_list->min_size() / 2 &&
      m_peer_list->available_list()->size() < m_peer_list->available_list()->max_size() / 4) {
    m_info->set_flags(DownloadInfo::flag_pex_active);

    if (m_context->state.size_pex() < m_context->state.max_size_pex())
      return protocol::StateUp::PEX_ENABLE;

    return 0;
  }

  if (m_info->is_pex_active() && m_connection_list->size() >= m_connection_list->min_size()) {
    m_info->unset_flags(DownloadInfo::flag_pex_active);
    return protocol::StateUp::PEX_DISABLE;
  }

  return 0;
}

void
PeerExchange::exchange() {
  if (!m_info->is_active())
    throw internal_error("PeerExchange::exchange called on inactive download.");

  int toggle_pex = update_state();
  pex_list current;

  for (auto& connection : *m_connection_list) {
    auto* pcb     = connection->m_ptr();
    auto* sa      = pcb->peer_info()->socket_address();
    auto* message = pcb->extension_message();

    if (!message->empty() && (message->data() == m_initial.data() || message->data() == m_delta.data())) {
      auto* buffer = new char[message->length()];
      std::memcpy(buffer, message->data(), message->length());
      message->set(buffer, buffer + message->length(), true);
    }

    if (pcb->peer_info()->listen_port() != 0 && sa->sa_family == AF_INET)
      current.push_back(SocketAddressCompact(reinterpret_cast<const sockaddr_in*>(sa)->sin_addr.s_addr, htons(pcb->peer_info()->listen_port())));

    if (!pcb->extensions()->is_remote_supported(ProtocolExtension::UT_PEX))
      continue;

    if (toggle_pex == protocol::StateUp::PEX_ENABLE) {
      pcb->set_peer_exchange(true);

      if (m_context->state.size_pex() >= m_context->state.max_size_pex())
        toggle_pex = 0;

    } else {
      if (!pcb->extensions()->is_local_enabled(ProtocolExtension::UT_PEX))
        continue;

      if (toggle_pex == protocol::StateUp::PEX_DISABLE) {
        pcb->set_peer_exchange(false);
        continue;
      }
    }

    pcb->do_peer_exchange();
  }

  update_messages(std::move(current));
}

void
PeerExchange::update_messages(pex_list current) {
  auto address_less = [](const auto& lhs, const auto& rhs) {
    return lhs.addr < rhs.addr || (lhs.addr == rhs.addr && lhs.port < rhs.port);
  };

  std::sort(current.begin(), current.end(), address_less);

  pex_list added;
  added.reserve(current.size());
  std::set_difference(current.begin(), current.end(), m_peers.begin(), m_peers.end(), std::back_inserter(added), address_less);

  pex_list removed;
  removed.reserve(m_peers.size());
  std::set_difference(m_peers.begin(), m_peers.end(), current.begin(), current.end(), std::back_inserter(removed), address_less);

  if (current.size() > DownloadInfo::max_size_pex_list()) {
    if (added.size() < current.size() - DownloadInfo::max_size_pex_list())
      throw internal_error("PeerExchange::update_messages: too few added peers.");

    added.erase(added.end() - (current.size() - DownloadInfo::max_size_pex_list()), added.end());
    auto erase_itr = std::set_difference(m_peers.begin(), m_peers.end(), removed.begin(), removed.end(), m_peers.begin(), address_less);
    m_peers.erase(erase_itr, m_peers.end());
    m_peers.insert(m_peers.end(), added.begin(), added.end());
    std::sort(m_peers.begin(), m_peers.end(), address_less);
  } else {
    m_peers.swap(current);
  }

  current.clear();
  m_delta.clear();

  if (!added.empty() || !m_peers.empty()) {
    m_delta = ProtocolExtension::generate_ut_pex_message(added, removed);
    m_initial.clear();
    m_initial = ProtocolExtension::generate_ut_pex_message(m_peers, current);
  }
}

} // namespace torrent::download

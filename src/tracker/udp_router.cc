#include "config.h"

#include "tracker/udp_router.h"
#include "net/udp_router_impl.h"

#include <algorithm>
#include <cassert>
#include <iterator>
#include <netdb.h>

#include "torrent/net/fd.h"
#include "torrent/net/resolver.h"
#include "torrent/net/socket_address.h"
#include "torrent/runtime/network_config.h"
#include "torrent/runtime/socket_manager.h"
#include "torrent/system/callbacks.h"
#include "torrent/system/poll.h"
#include "torrent/system/types.h"
#include "torrent/utils/log.h"

#define LT_LOG(log_fmt, ...)                                            \
  lt_log_print(LOG_TRACKER_REQUESTS, "udp-router : " log_fmt, __VA_ARGS__);
  // lt_log_print_subsystem(LOG_TRACKER_REQUESTS, "udp_router", "%p : " log_fmt, static_cast<TrackerWorker*>(this), __VA_ARGS__);

// TODO: Add m_connections::iterator to info so we don't need to look them up. We should be able to
// replace unordered_map with map then to reduce memory usage after initial startup tracker rush.

namespace torrent::tracker {

int
UdpRouterInfo::empty_write() {
  throw internal_error("UdpRouter::do_write() prepare function did not write any data.");
}

void
UdpRouterInfo::log_write(const sockaddr*, int) {}

UdpRouter::UdpRouter()
  : m_random_engine(create_random_engine()) {}

UdpRouter::~UdpRouter() {
  // this_thread::resolver()->cancel(m_resolver_callback_id);
}

void
UdpRouter::connect(c_sa_shared_ptr address, connection_params params) {
  if (!is_open())
    return;

  assert(m_thread == this_thread::thread());
  validate_address(address);

  auto itr = connect_unsafe(std::move(address), params);

  try_write_with_queues(itr->first, &itr->second);
}

void
UdpRouter::connect(const std::string hostname, uint16_t port, connection_params params) {
  if (!is_open())
    return;

  assert(m_thread == this_thread::thread());
  assert(!hostname.empty());
  assert(port != 0);

  auto [sa, sa_compatible] = sa_lookup_numeric(hostname, router_family());

  if (!sa_compatible)
    return;

  if (sa != nullptr) {
    sap_set_port(sa, port);
    connect(std::move(sa), params);
    return;
  }

  auto itr = connect_unsafe(nullptr, params);

  auto fn = [this, id = itr->first, port](c_sin_shared_ptr sin, int err, c_sin6_shared_ptr sin6, int err6) {
      resolved_hostname(id, port, sin, err, sin6, err6);
    };

  this_thread::resolver()->resolve_both(m_resolver_callback_id, hostname, router_family(), std::move(fn));
}

UdpRouter::connection_map::iterator
UdpRouter::connect_unsafe(c_sa_shared_ptr address, connection_params params) {
  assert(is_open());
  assert(address == nullptr || address->sa_family == router_family());
  assert(params.prepare);
  assert(params.process);
  assert(params.failure);
  assert(params.connected);

  connection_map::iterator itr;

  while (true) {
    key_type id = m_random_engine();

    if (id == 0)
      continue;

    auto [new_itr, inserted] = m_connections.try_emplace(id, connection_info{});

    if (inserted) {
      itr = new_itr;
      break;
    }
  }

  itr->second.address     = std::move(address);
  itr->second.prepare     = std::move(params.prepare);
  itr->second.process     = std::move(params.process);
  itr->second.failure     = std::move(params.failure);
  itr->second.packet_sent = std::move(params.packet_sent);

  params.connected(itr->first);
  return itr;
}

void
UdpRouter::resolved_hostname(key_type id, uint16_t port, c_sin_shared_ptr& sin, int err, c_sin6_shared_ptr& sin6, int err6) {
  auto itr = m_connections.find(id);

  if (itr == m_connections.end()) {
    LT_LOG("received hostname for unknown connection : id:%" PRIx32, id);
    return;
  }

  if (itr->second.address != nullptr)
    throw internal_error("UdpRouter::resolved_hostname() called but connection already has an address.");

  if (itr->second.failure == nullptr) {
    disconnect_unsafe(itr);
    return;
  }

  auto error_fn = [this, id, itr](int err) {
      LT_LOG("failed to resolve hostname : id:%" PRIx32 " error:%s", id, system::gai_enum_error(err));
      disconnect_failure_unsafe(itr, 0, err);
    };

  sa_unique_ptr sa;

  switch (router_family()) {
  case AF_INET:
    if (sin == nullptr && err == 0)
      throw internal_error("UdpRouter::resolved_hostname() sin == nullptr but err == 0");

    if (err != 0)
      return error_fn(err);

    sa = sa_copy_in(sin.get());
    break;

  case AF_INET6:
    if (sin6 == nullptr && err6 == 0)
      throw internal_error("UdpRouter::resolved_hostname() sin6 == nullptr but err6 == 0");

    if (err6 != 0)
      return error_fn(err6);

    sa = sa_copy_in6(sin6.get());
    break;

  default:
    throw internal_error("UdpRouter::resolved_hostname() called but router socket address has unsupported family.");
  };

  sap_set_port(sa, port);

  itr->second.address = std::move(sa);

  try_write_with_queues(id, &itr->second);
}


UdpRouterInfo::key_type
UdpRouterInfo::peek_transaction_id(const sockaddr*, ProtocolBuffer<2048>& buffer) {
  if (buffer.size_end() < 8)
    return 0;

  buffer.read_32();

  key_type transaction_id = buffer.read_32();

  buffer.reset_position();
  return transaction_id;
}

} // namespace torrent::tracker

template class torrent::net::UdpRouterBase<torrent::tracker::UdpRouterInfo>;

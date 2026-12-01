#include "config.h"

#include "dht/udp_router.h"
#include "net/udp_router_impl.h"

#include <algorithm>
#include <cassert>
#include <cerrno>
#include <iterator>
#include <netdb.h>

#include "dht/dht_transaction.h"
#include "torrent/object_stream.h"
#include "torrent/object_static_map.h"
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
  lt_log_print(LOG_DHT_ROUTER, "udp-router : " log_fmt, __VA_ARGS__);

#define LT_LOG_DUMP(data, size, log_fmt, ...)                           \
  lt_log_print_dump(LOG_DHT_ROUTER, data, size, "udp-router : " log_fmt, __VA_ARGS__);

#define LT_LOG_DEBUG(log_fmt, ...)                                      \
  lt_log_print(LOG_DHT_ROUTER, "udp-router : " log_fmt, __VA_ARGS__);

// TODO: Add m_connections::iterator to info so we don't need to look them up. We should be able to
// replace unordered_map with map then to reduce memory usage after initial startup dht rush.

namespace torrent {

enum dht_key_keys {
  key_key_t,
  key_key_LAST,
};

struct dht_key_message : public static_map_type<dht_key_keys, key_key_LAST> {
  using base_type = static_map_type<dht_key_keys, key_key_LAST>;
};

template <>
const dht_key_message::key_list_type dht_key_message::base_type::keys = {
  { key_key_t, "t*S" }
};

}

namespace torrent::dht {

int
UdpRouterInfo::empty_write() {
  return EINVAL;
}

void
UdpRouterInfo::log_write(const sockaddr* address, int bytes_written) {
  LT_LOG_DEBUG("wrote datagram : address:%s : %d bytes", sa_pretty_str(address).c_str(), bytes_written);
}

void
UdpRouterInfo::process_datagram(UdpRouter& router, sockaddr* address, ProtocolBuffer<2048>& buffer, int bytes_read) {
  router.process_datagram(address, buffer, bytes_read);
}

UdpRouter::UdpRouter()
  : m_random_engine(create_random_engine()),
    m_unknown_callback([](auto, auto, auto&) {}) {}

UdpRouter::~UdpRouter() {
  // this_thread::resolver()->cancel(m_resolver_callback_id);
}

void
UdpRouter::open(int family, uint16_t port) {
  if (is_open())
    throw internal_error("UdpRouter::open() called but router is already open.");

  if (family != AF_INET && family != AF_INET6)
    throw internal_error("UdpRouter::open() called with unsupported family.");

  m_thread = this_thread::thread();

  auto [addr, device_name] = runtime::network_config()->bind_address_for_udp_connect(family);

  if (addr == nullptr) {
    LT_LOG("could not open udp router : blocked or invalid bind address : family:%s", system::sa_family_enum(family));
    return;
  }

  if (addr->sa_family != family)
    throw internal_error("UdpRouter::open() bind address family does not match requested family.");

  auto bind_address = sa_copy(addr.get());
  sap_set_port(bind_address, port);

  fd_flags open_flags = fd_flag_datagram | fd_flag_nonblock;

  // TODO; For DHT we require v4-mapped addresses to be disabled, while tracker requests... This
  // needs to be looked at closer.
  //
  // Both dht and tracker should disable v4-mapped addresses when dual-stack is used, while if the
  // client only has ipv6, it should still be able to connect to ipv4 nodes.
  //
  // Yet we separate the DhtServer and UdpTracker code paths for ipv4 and ipv6, so v4-mapped
  // connections would need to use the ipv6 UdpRouter(s), while the DhtServer/UdpTracker are split
  // by family.
  if (family == AF_INET6)
    open_flags |= fd_flag_v6only;

  int fd = open_socket(family, open_flags, bind_address.get(), device_name);

  if (fd == -1)
    return;

  LT_LOG("opened udp router : family:%s bind_address:%s", system::sa_family_enum(family), sap_pretty_str(bind_address).c_str());

  register_socket(fd, std::move(bind_address), device_name);
}

void
UdpRouter::close() {
  if (!is_open())
    return;

  close_socket();

  while (!m_connections.empty())
    disconnect_failure_unsafe(m_connections.begin(), ECANCELED, 0);

  m_write_queue.clear();
  m_timeout_queue.clear();

  LT_LOG("closed udp router", 0);
}

void
UdpRouter::updated_network_config(int family) {
  assert(m_thread == this_thread::thread());

  auto [bind_address, device_name] = runtime::network_config()->bind_address_for_udp_connect(family);

  if (bind_address == nullptr) {
    LT_LOG("closing udp router due to invalid or blocked bind address : family:%s", system::sa_family_enum(family));
    close();
    return;
  }

  if (bind_address->sa_family != family && bind_address->sa_family != AF_UNSPEC)
    throw internal_error("UdpRouter::updated_network_config() got bind address with wrong family.");

  if (sa_equal(bind_address.get(), socket_address()) && device_name == socket_device_name())
    return;

  LT_LOG("udp router bind address changed : old:%s new:%s", sa_pretty_str(socket_address()).c_str(), sa_pretty_str(bind_address.get()).c_str());

  auto port = sa_port(socket_address());

  close();

  if (port != 0)
    open(family, port);
}

void
UdpRouter::connect(key_type id, c_sa_shared_ptr address, connection_params params) {
  if (!is_open())
    return;

  assert(m_thread == this_thread::thread());
  validate_address(address);

  auto itr = connect_unsafe(id, std::move(address), params);

  try_write_with_queues(itr->first, &itr->second);
}

UdpRouter::connection_map::iterator
UdpRouter::connect_unsafe(key_type id, c_sa_shared_ptr address, connection_params params) {
  assert(is_open());
  assert(address == nullptr || address->sa_family == router_family());
  assert(params.prepare);
  // assert(params.process);
  assert(params.failure);

  auto [itr, inserted] = m_connections.try_emplace(id, connection_info{});

  if (!inserted) {
    if (itr->second.address != nullptr)
      throw internal_error("UdpRouter::connect_unsafe() called with an existing connection ID that is already connected.");

    if (itr->second.prepare != nullptr || itr->second.failure != nullptr)
      throw internal_error("UdpRouter::connect_unsafe() called with an existing connection ID that has callbacks set.");
  }

  itr->second.address     = std::move(address);
  itr->second.prepare     = std::move(params.prepare);
  itr->second.process     = std::move(params.process);
  itr->second.failure     = std::move(params.failure);
  itr->second.timeout     = std::move(params.timeout);
  itr->second.packet_sent = std::move(params.packet_sent);

  return itr;
}

UdpRouter::key_type
peek_transaction_id(const sockaddr* sa, UdpRouter::buffer_type& buffer) {
  dht_key_message message;

  auto data = reinterpret_cast<const char*>(buffer.begin());

  try {
    static_map_read_bencode(data, data + buffer.size_end(), message);
  } catch (const bencode_error& e) {
    LT_LOG_DUMP(buffer.begin(), buffer.size_end(), "malformed datagram : address:%s error:%s", sa_pretty_str(sa).c_str(), e.what());
    return 0;
  }

  if (!message[key_key_t].is_raw_string()) {
    LT_LOG_DUMP(buffer.begin(), buffer.size_end(), "datagram without transaction id : address:%s", sa_pretty_str(sa).c_str());
    return 0;
  }

  auto& txid = message[key_key_t].as_raw_string();

  if (txid.size() == 0 || txid.size() > 4) {
    LT_LOG_DUMP(buffer.begin(), buffer.size_end(), "datagram with unsupported transaction id size : address:%s size:%zu",
                sa_pretty_str(sa).c_str(), txid.size());
    return 0;
  }

  return DhtTransaction::key(sa, txid.data(), txid.size());
}

void
UdpRouter::process_datagram(sockaddr* address, buffer_type& buffer, int bytes_read) {
  key_type transaction_id = peek_transaction_id(address, buffer);

  if (transaction_id == 0) {
    LT_LOG_DEBUG("received datagram with invalid transaction ID : address:%s", sa_pretty_str(address).c_str());
    return;
  }

  // It's quicker to do transaction-id lookup and then verify the address.
  auto itr = m_connections.find(transaction_id);

  if (itr == m_connections.end()) {
    LT_LOG_DEBUG("received unknown datagram : id:%" PRIx64 " bytes:%d address:%s",
                 transaction_id, bytes_read, sa_pretty_str(address).c_str());

    m_unknown_callback(transaction_id, address, buffer);
    return;
  }

  // While the id is random, the dht can still send brute-force it so check that we're did not
  // disconnect before hostname resolved.
  if (itr->second.address == nullptr)
    return;

  if (!sa_equal(address, itr->second.address.get()))
    return;

  LT_LOG_DEBUG("received datagram : id:%" PRIx64 " bytes:%d address:%s",
               transaction_id, bytes_read, sa_pretty_str(address).c_str());

  auto process = itr->second.process;

  if (process != nullptr && !process(transaction_id, buffer)) {
    auto current = m_connections.find(transaction_id);

    if (current != m_connections.end())
      disconnect_unsafe(current);
  }
}

} // namespace torrent::dht

template class torrent::net::UdpRouterBase<torrent::dht::UdpRouterInfo>;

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

UdpRouter::UdpRouter()
  : m_random_engine(create_random_engine()),
    m_unknown_callback([](auto, auto, auto&) {}) {}

UdpRouter::~UdpRouter() {
  // this_thread::resolver()->cancel(m_resolver_callback_id);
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

UdpRouterInfo::key_type
UdpRouterInfo::peek_transaction_id(const sockaddr* sa, ProtocolBuffer<2048>& buffer) {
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
UdpRouterInfo::invalid_datagram(const sockaddr* address) {
  LT_LOG_DEBUG("received datagram with invalid transaction ID : address:%s", sa_pretty_str(address).c_str());
}

void
UdpRouterInfo::unknown_datagram(UdpRouter& router, key_type id, sockaddr* address, ProtocolBuffer<2048>& buffer, int bytes_read) {
  LT_LOG_DEBUG("received unknown datagram : id:%" PRIx64 " bytes:%d address:%s", id, bytes_read, sa_pretty_str(address).c_str());
  router.m_unknown_callback(id, address, buffer);
}

void
UdpRouterInfo::log_received(key_type id, const sockaddr* address, int bytes_read) {
  LT_LOG_DEBUG("received datagram : id:%" PRIx64 " bytes:%d address:%s", id, bytes_read, sa_pretty_str(address).c_str());
}

} // namespace torrent::dht

template class torrent::net::UdpRouterBase<torrent::dht::UdpRouterInfo>;

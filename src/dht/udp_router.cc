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

UdpRouter::UdpRouter()
  : m_unknown_callback([](auto, auto, auto&) {}) {}

UdpRouter::~UdpRouter() {
  // this_thread::resolver()->cancel(m_resolver_callback_id);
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
UdpRouterInfo::unknown_datagram(UdpRouter& router, key_type id, sockaddr* address, buffer_type& buffer) {
  router.m_unknown_callback(id, address, buffer);
}

} // namespace torrent::dht

template class torrent::net::UdpRouterBase<torrent::dht::UdpRouterInfo>;

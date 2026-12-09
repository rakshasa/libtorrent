#ifndef LIBTORRENT_DHT_UDP_ROUTER_H
#define LIBTORRENT_DHT_UDP_ROUTER_H

#include <deque>
#include <functional>
#include <random>
#include <unordered_map>

#include "net/protocol_buffer.h"
#include "net/socket_datagram.h"
#include "torrent/system/scheduler.h"
#include "torrent/utils/list_buckets.h"

namespace torrent::dht {

struct UdpRouterInfo {
  using key_type    = uint64_t;
  using buffer_type = ProtocolBuffer<2048>;

  struct connection_params {
    std::function<void(key_type, buffer_type&)> prepare;
    std::function<bool(key_type, buffer_type&)> process;
    std::function<void(key_type, int, int)> failure;
    std::function<bool(key_type, unsigned int)> timeout;
    std::function<void(key_type)> packet_sent;
  };

  static constexpr int         log_group                       = LOG_DHT_ROUTER;
  static constexpr const char* type_name                       = "dht_udp_router";
  static constexpr bool        require_nonzero_id              = true;
  static constexpr bool        use_bind_port                   = true;
  static constexpr bool        use_ipv6_only                   = true;
  static constexpr bool        use_cancel_on_close             = true;
  static constexpr bool        use_debug_logging               = true;
  static constexpr bool        supports_transfer               = false;
  static constexpr bool        supports_hostname               = false;
  static constexpr bool        supports_connected_callback     = false;
  static constexpr bool        supports_timeout_callback       = true;
  static constexpr bool        require_external_transaction_id = true;
  static constexpr bool        supports_unknown_callback       = true;
  static constexpr bool        use_reentrant_process           = true;

  static int          empty_write();
  static key_type     peek_transaction_id(const sockaddr* address, ProtocolBuffer<2048>& buffer);
};

class UdpRouter : public net::UdpRouterBase<UdpRouterInfo> {
};

} // namespace torrent::dht

#endif

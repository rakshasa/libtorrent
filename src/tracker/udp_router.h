#ifndef LIBTORRENT_TRACKER_UDP_ROUTER_H
#define LIBTORRENT_TRACKER_UDP_ROUTER_H

#include <deque>
#include <functional>
#include <random>
#include <unordered_map>

#include "net/protocol_buffer.h"
#include "net/socket_datagram.h"
#include "torrent/system/scheduler.h"
#include "torrent/utils/list_buckets.h"

namespace torrent::tracker {

struct UdpRouterInfo {
  using key_type    = uint32_t;
  using buffer_type = ProtocolBuffer<2048>;

  struct connection_params {
    std::function<void(key_type, buffer_type&)> prepare;
    std::function<bool(key_type, buffer_type&)> process;
    std::function<void(key_type, int, int)> failure;
    std::function<void(key_type)> connected;
    std::function<void(key_type)> packet_sent;
  };

  static constexpr int         log_group                       = LOG_TRACKER_REQUESTS;
  static constexpr const char* type_name                       = "tracker_udp_router";
  static constexpr bool        require_nonzero_id              = false;
  static constexpr bool        use_bind_port                   = false;
  static constexpr bool        use_ipv6_only                   = false;
  static constexpr bool        use_cancel_on_close             = false;
  static constexpr bool        use_debug_logging               = false;
  static constexpr bool        supports_transfer               = true;
  static constexpr bool        supports_hostname               = true;
  static constexpr bool        supports_connected_callback     = true;
  static constexpr bool        supports_timeout_callback       = false;
  static constexpr bool        require_external_transaction_id = false;
  static constexpr bool        supports_unknown_callback       = false;
  static constexpr bool        use_reentrant_process           = false;

  static int          empty_write();
  static key_type     peek_transaction_id(const sockaddr* address, ProtocolBuffer<2048>& buffer);
};

class UdpRouter : public net::UdpRouterBase<UdpRouterInfo> {
};

} // namespace torrent::tracker

#endif

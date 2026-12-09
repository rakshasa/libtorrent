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

class UdpRouter;

struct UdpRouterInfo {
  using key_type    = uint32_t;
  using router_type = UdpRouter;

  static constexpr int  log_group          = LOG_TRACKER_REQUESTS;
  static constexpr bool require_nonzero_id = false;

  static int          empty_write();
  static void         log_write(const sockaddr* address, int bytes_written);
  static void         process_datagram(UdpRouter& router, sockaddr* address, ProtocolBuffer<2048>& buffer, int bytes_read);
};

class UdpRouter : public net::UdpRouterBase<UdpRouterInfo> {
public:
  using connected_func   = std::function<void(key_type)>;

  struct connection_params {
    std::function<void(key_type, buffer_type&)> prepare;
    std::function<bool(key_type, buffer_type&)> process;
    std::function<void(key_type, int, int)>     failure;
    std::function<void(key_type)>               connected;
    std::function<void(key_type)>               packet_sent;
    std::function<bool(key_type, unsigned int)> timeout;
  };

  static constexpr int  log_group                       = LOG_TRACKER_REQUESTS;
  static constexpr auto type_name                       = "tracker_udp_router";
  static constexpr bool require_nonzero_id              = false;
  static constexpr bool use_bind_port                   = false;
  static constexpr bool use_ipv6_only                   = false;
  static constexpr bool use_debug_logging               = false;
  static constexpr bool supports_transfer               = true;
  static constexpr bool supports_hostname               = true;
  static constexpr bool supports_connected_callback     = true;
  static constexpr bool supports_timeout_callback       = true;
  static constexpr bool require_external_transaction_id = false;
  static constexpr bool supports_unknown_callback       = false;
  static constexpr bool use_reentrant_process           = false;

  const char*         type_name() const override { return "tracker_udp_router"; }

  // TODO: Listen to network_config updates and reopen if necessary.
  // TODO: Add callback subscription for network_config updates.

  void                open(int family);
  void                close();

  void                updated_network_config(int family);

  // TODO: Add option for single-try.

  // These may call prepare_fn with the new id before returning, except for when hostname lookup is
  // required.
  //
  // When process_fn is called, return false to disconnect and true to do nothing. (E.g. unknown
  // packet or transferred connection)

  void                connect(c_sa_shared_ptr address, connection_params params);
  void                connect(const std::string hostname, uint16_t port, connection_params params);

  void                transfer(key_type id, connection_params params);

private:
  friend struct UdpRouterInfo;
  UdpRouter(const UdpRouter&) = delete;
  UdpRouter& operator=(const UdpRouter&) = delete;

  connection_map::iterator connect_unsafe(c_sa_shared_ptr address, connection_params params);

  void                resolved_hostname(key_type id, uint16_t port, c_sin_shared_ptr& sin, int err, c_sin6_shared_ptr& sin6, int err6);

  key_type            peek_transaction_id(buffer_type& buffer) const;

  void                process_datagram(sockaddr* address, buffer_type& buffer);

  // TODO: Change Thread/Scheduler callbacks to use deque, and create callback handles.

  random_engine         m_random_engine;
};

} // namespace torrent::tracker

#endif

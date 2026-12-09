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

class UdpRouter;

struct UdpRouterInfo {
  using key_type    = uint64_t;
  using router_type = UdpRouter;
  using buffer_type = ProtocolBuffer<2048>;

  struct connection_params {
    std::function<void(key_type, buffer_type&)> prepare;
    std::function<bool(key_type, buffer_type&)> process;
    std::function<void(key_type, int, int)> failure;
    std::function<bool(key_type, unsigned int)> timeout;
    std::function<void(key_type)> packet_sent;
  };

  static constexpr int  log_group          = LOG_DHT_ROUTER;
  static constexpr bool require_nonzero_id = true;
  static constexpr bool bind_port          = true;
  static constexpr bool ipv6_only          = true;
  static constexpr bool cancel_on_close    = true;
  static constexpr bool supports_transfer  = false;
  static constexpr bool has_unknown_callback = true;
  static constexpr bool reentrant_process  = true;

  static int          empty_write();
  static void         log_write(const sockaddr* address, int bytes_written);
  static key_type     peek_transaction_id(const sockaddr* address, ProtocolBuffer<2048>& buffer);
  static void         invalid_datagram(const sockaddr* address);
  static void         unknown_datagram(UdpRouter& router, key_type id, sockaddr* address, ProtocolBuffer<2048>& buffer, int bytes_read);
  static void         log_received(key_type id, const sockaddr* address, int bytes_read);
};

class UdpRouter : public net::UdpRouterBase<UdpRouterInfo> {
public:
  using unknown_func     = std::function<void(key_type, sockaddr*, buffer_type&)>;

  using connection_params = UdpRouterInfo::connection_params;

  UdpRouter();
  ~UdpRouter();

  const char*         type_name() const override { return "dht_udp_router"; }

  bool                has_connection_id(key_type id) const;

  void                set_unknown_callback(unknown_func fn);

  // TODO: Listen to network_config updates and reopen if necessary.
  // TODO: Add callback subscription for network_config updates.

  // TODO: Add option for single-try.

  // These may call prepare_fn with the new id before returning, except for when hostname lookup is
  // required.
  //
  // When process_fn is called, return false to disconnect and true to do nothing. (E.g. unknown
  // packet or transferred connection)

  void                connect(key_type id, c_sa_shared_ptr address, connection_params params);

private:
  friend struct UdpRouterInfo;
  UdpRouter(const UdpRouter&) = delete;
  UdpRouter& operator=(const UdpRouter&) = delete;

  connection_map::iterator connect_unsafe(key_type id, c_sa_shared_ptr address, connection_params params);

  // TODO: Change Thread/Scheduler callbacks to use deque, and create callback handles.

  random_engine         m_random_engine;
  unknown_func          m_unknown_callback;
};

inline bool UdpRouter::has_connection_id(key_type id) const  { return m_connections.find(id) != m_connections.end(); }
inline void UdpRouter::set_unknown_callback(unknown_func fn) { m_unknown_callback = std::move(fn); }

} // namespace torrent::dht

#endif

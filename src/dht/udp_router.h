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

  static constexpr int  log_group          = LOG_DHT_ROUTER;
  static constexpr bool require_nonzero_id = true;

  static int          empty_write();
  static void         log_write(const sockaddr* address, int bytes_written);
  static void         process_datagram(UdpRouter& router, sockaddr* address, ProtocolBuffer<2048>& buffer, int bytes_read);
};

class UdpRouter : public net::UdpRouterBase<UdpRouterInfo> {
public:
  using unknown_func     = std::function<void(key_type, sockaddr*, buffer_type&)>;

  struct connection_params {
    prepare_func        prepare;
    process_func        process;
    failure_func        failure;
    timeout_func        timeout;

    packet_sent_func    packet_sent;
  };

  UdpRouter();
  ~UdpRouter();

  const char*         type_name() const override { return "dht_udp_router"; }

  bool                has_connection_id(key_type id) const;

  void                set_unknown_callback(unknown_func fn);

  // TODO: Listen to network_config updates and reopen if necessary.
  // TODO: Add callback subscription for network_config updates.

  void                open(int family, uint16_t port);
  void                close();

  void                updated_network_config(int family);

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

  void                process_datagram(sockaddr* address, buffer_type& buffer, int bytes_read);

  // TODO: Change Thread/Scheduler callbacks to use deque, and create callback handles.

  random_engine         m_random_engine;
  unknown_func          m_unknown_callback;
};

inline bool UdpRouter::has_connection_id(key_type id) const  { return m_connections.find(id) != m_connections.end(); }
inline void UdpRouter::set_unknown_callback(unknown_func fn) { m_unknown_callback = std::move(fn); }

} // namespace torrent::dht

#endif

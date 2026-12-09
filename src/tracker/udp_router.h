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
  using key_type = uint32_t;
};

class UdpRouter : public net::UdpRouterBase<UdpRouterInfo> {
public:
  using buffer_type   = ProtocolBuffer<2048>;
  using random_engine = std::independent_bits_engine<std::mt19937, 32, key_type>;

  using prepare_func     = std::function<void(key_type, buffer_type&)>;
  using process_func     = std::function<bool(key_type, buffer_type&)>;
  using failure_func     = std::function<void(key_type, int, int)>;
  using connected_func   = std::function<void(key_type)>;
  using packet_sent_func = std::function<void(key_type)>;

  static constexpr size_t       max_retries        = 3;
  static constexpr unsigned int max_read_datagrams = 64;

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

  void                disconnect(key_type id);
  void                try_disconnect(key_type id);

private:
  UdpRouter(const UdpRouter&) = delete;
  UdpRouter& operator=(const UdpRouter&) = delete;

  struct connection_info;

  using connection_map     = std::unordered_map<key_type, connection_info>;
  using write_queue_type   = std::deque<std::pair<key_type, connection_info*>>;
  using timeout_queue_type = utils::list_buckets<std::tuple<key_type, std::chrono::seconds, connection_info*>, max_retries>;

  // TODO: Add itr to self in connection_map.

  struct connection_info {
    c_sa_shared_ptr      address;

    prepare_func         prepare{};
    process_func         process{};
    failure_func         failure{};

    // Do not change the connection in this callback.
    packet_sent_func     packet_sent{};

    unsigned int         retry_count{};

    connection_info**    queue_ptr{};
    connection_info**    timeout_ptr{};
  };

  connection_map::iterator connect_unsafe(c_sa_shared_ptr address, connection_params params);
  void                     disconnect_unsafe(connection_map::iterator itr);
  void                     disconnect_and_clear_unsafe(connection_map::iterator itr);
  void                     disconnect_failure_unsafe(connection_map::iterator itr, int errno_err, int gai_err);

  int                 router_family() const;

  void                resolved_hostname(key_type id, uint16_t port, c_sin_shared_ptr& sin, int err, c_sin6_shared_ptr& sin6, int err6);

  bool                try_write_with_queues(key_type id, connection_info* info);
  [[nodiscard]] int   try_write(key_type id, connection_info* info);
  [[nodiscard]] int   do_write(key_type id, connection_info* info);

  void                clear_timeout(connection_info* info);
  void                queue_timeout(key_type id, connection_info* info);
  void                queue_write(key_type id, connection_info* info);

  key_type            peek_transaction_id(buffer_type& buffer) const;

  void                receive_timeout();

  void                event_read() override;
  void                event_write() override;
  void                event_error() override;

  // TODO: Change Thread/Scheduler callbacks to use deque, and create callback handles.

  system::Thread*       m_thread;
  random_engine         m_random_engine;

  connection_map        m_connections;
  write_queue_type      m_write_queue;
  timeout_queue_type    m_timeout_queue;

  system::SchedulerEntry m_task_timeout;

  system::callback_id   m_resolver_callback_id;
};

class UdpRouter : public net::UdpRouterBase<UdpRouterInfo> {
};

} // namespace torrent::tracker

#endif

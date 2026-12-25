#ifndef LIBTORRENT_NET_UDP_ROUTER_BASE_H
#define LIBTORRENT_NET_UDP_ROUTER_BASE_H

#include <cassert>
#include <functional>
#include <limits>
#include <random>
#include <type_traits>
#include <unordered_map>

#include "net/protocol_buffer.h"
#include "net/socket_datagram.h"
#include "torrent/exceptions.h"
#include "torrent/ext/deque_buckets.h"
#include "torrent/ext/list_buckets.h"
#include "torrent/net/fd.h"
#include "torrent/system/scheduler.h"

namespace torrent::net {

template <typename Info>
class UdpRouterBase : public SocketDatagram {
public:
  using key_type          = typename Info::key_type;
  using connection_params = typename Info::connection_params;

  using buffer_type       = ProtocolBuffer<2048>;
  using random_engine     = std::independent_bits_engine<std::mt19937, std::numeric_limits<key_type>::digits, key_type>;

  using prepare_func      = std::function<void(key_type, buffer_type&)>;
  using process_func      = std::function<bool(key_type, buffer_type&)>;
  using failure_func      = std::function<void(key_type, int, int)>;
  using unknown_func      = std::function<void(key_type, sockaddr*, buffer_type&)>;
  using connected_func    = std::function<void(key_type)>;
  using packet_sent_func  = std::function<void(key_type, unsigned int)>;
  using timeout_func      = std::function<bool(key_type, unsigned int)>;

  static constexpr size_t       max_retries        = 3;
  static constexpr unsigned int max_read_datagrams = 64;

  UdpRouterBase();

  const char*         type_name() const override;

  bool                has_connection_id(key_type id) const;

  template <typename T = Info>
  void                open(int family);
  template <typename T = Info>
  void                open(int family, uint16_t port);

  void                close();

  template <typename T = Info>
  void                connect(key_type id, c_sa_shared_ptr address, connection_params params);
  template <typename T = Info>
  void                reply(key_type id, c_sa_shared_ptr address, connection_params params);
  template <typename T = Info>
  void                connect(c_sa_shared_ptr address, connection_params params);
  template <typename T = Info>
  void                connect(const std::string hostname, uint16_t port, connection_params params);

  template <typename T = Info>
  void                transfer(key_type id, typename T::connection_params params);

  void                disconnect(key_type id);
  void                try_disconnect(key_type id);

  void                updated_network_config(int family);

  template <typename T = Info>
  void                set_unknown_callback(unknown_func fn);

protected:
  static random_engine create_random_engine();

  struct unused_unknown_callback {};

  struct connection_info {
    c_sa_shared_ptr      address;

    prepare_func         prepare{};
    process_func         process{};
    failure_func         failure{};
    timeout_func         timeout{};

    // Do not change the connection in this callback.
    packet_sent_func     packet_sent{};

    unsigned int         retry_count{};
    unsigned int         priority{};
    bool                 one_shot{};

    connection_info**    queue_ptr{};
    connection_info**    timeout_ptr{};
  };

  using connection_map     = std::unordered_map<key_type, connection_info>;
  using write_queue_type   = ext::deque_buckets<std::pair<key_type, connection_info*>, Info::write_queue_buckets>;
  using timeout_queue_type = ext::list_buckets<std::tuple<key_type, std::chrono::seconds, connection_info*>, max_retries>;

  void                              connect_address(key_type id, c_sa_shared_ptr address, connection_params params, bool one_shot = false);
  void                              connect_hostname(const std::string& hostname, uint16_t port, connection_params params);
  typename connection_map::iterator connect_unsafe(key_type id, c_sa_shared_ptr address, connection_params params);

  void                resolved_hostname(key_type id, uint16_t port, c_sin_shared_ptr& sin, int err, c_sin6_shared_ptr& sin6, int err6);

  void                disconnect_unsafe(typename connection_map::iterator itr);
  void                disconnect_and_clear_unsafe(typename connection_map::iterator itr);
  void                disconnect_failure_unsafe(typename connection_map::iterator itr, int errno_err, int gai_err);

  int                 router_family() const { return socket_address()->sa_family; }

  void                open_impl(int family, uint16_t port);
  int                 open_socket(int family, fd_flags flags, const sockaddr* bind_address, const std::string& device_name);

  void                register_socket(int fd, sa_unique_ptr bind_address, const std::string& device_name);
  void                close_socket();

  void                validate_address(const c_sa_shared_ptr& address) const;

  bool                try_write_with_queues(key_type id, connection_info* info);
  [[nodiscard]] int   try_write(key_type id, connection_info* info);
  [[nodiscard]] int   do_write(key_type id, connection_info* info);

  void                clear_timeout(connection_info* info);
  void                queue_timeout(key_type id, connection_info* info);
  void                queue_write(key_type id, connection_info* info);

  unsigned int        next_timeout_bucket() const;
  void                receive_timeout();

  void                process_datagram(sockaddr* address, buffer_type& buffer, int bytes_read);

  void                event_read() override;
  void                event_write() override;
  void                event_error() override;

  system::Thread*        m_thread{};

  connection_map         m_connections;
  write_queue_type       m_write_queue;
  timeout_queue_type     m_timeout_queue;

  system::SchedulerEntry m_task_timeout;

  system::callback_id    m_resolver_callback_id;
  random_engine          m_random_engine;

  unknown_func           m_unknown_callback;
};

template <typename Info>
inline const char*
UdpRouterBase<Info>::type_name() const {
  return Info::type_name;
}

template <typename Info>
inline bool
UdpRouterBase<Info>::has_connection_id(key_type id) const {
  return m_connections.find(id) != m_connections.end();
}

template <typename Info>
template <typename T>
inline void
UdpRouterBase<Info>::set_unknown_callback(unknown_func fn) {
  static_assert(Info::supports_unknown_callback && std::is_same_v<T, Info>, "This router does not support an unknown-packet callback.");
  if constexpr (Info::supports_unknown_callback)
    m_unknown_callback = std::move(fn);
}

template <typename Info>
template <typename T>
inline void
UdpRouterBase<Info>::open(int family) {
  static_assert(!Info::use_bind_port && std::is_same_v<T, Info>, "This router requires an explicit port.");
  open_impl(family, 0);
}

template <typename Info>
template <typename T>
inline void
UdpRouterBase<Info>::open(int family, uint16_t port) {
  static_assert(Info::use_bind_port && std::is_same_v<T, Info>, "This router does not accept an explicit port.");
  open_impl(family, port);
}

template <typename Info>
template <typename T>
inline void
UdpRouterBase<Info>::connect(key_type id, c_sa_shared_ptr address, connection_params params) {
  static_assert(Info::require_external_transaction_id && std::is_same_v<T, Info>, "This router generates transaction IDs.");
  connect_address(id, std::move(address), std::move(params));
}

template <typename Info>
template <typename T>
inline void
UdpRouterBase<Info>::reply(key_type id, c_sa_shared_ptr address, connection_params params) {
  static_assert(Info::require_external_transaction_id && std::is_same_v<T, Info>, "This router generates transaction IDs.");
  connect_address(id, std::move(address), std::move(params), true);
}

template <typename Info>
template <typename T>
inline void
UdpRouterBase<Info>::connect(c_sa_shared_ptr address, connection_params params) {
  static_assert(!Info::require_external_transaction_id && std::is_same_v<T, Info>, "This router requires a transaction ID.");
  connect_address(0, std::move(address), std::move(params));
}

template <typename Info>
template <typename T>
inline void
UdpRouterBase<Info>::connect(const std::string hostname, uint16_t port, connection_params params) {
  static_assert(Info::supports_hostname && std::is_same_v<T, Info>, "This router does not support hostname lookup.");
  connect_hostname(hostname, port, std::move(params));
}

template <typename Info>
template <typename T>
inline void
UdpRouterBase<Info>::transfer(key_type id, typename T::connection_params params) {
  static_assert(Info::supports_transfer && std::is_same_v<T, Info>, "This router does not support transfer.");
  if constexpr (Info::supports_transfer) {
    assert(m_thread == this_thread::thread());

    auto itr = m_connections.find(id);

    if (itr == m_connections.end())
      throw internal_error("UdpRouter::transfer_connection() called with invalid connection ID.");

    if (itr->second.address == nullptr)
      throw internal_error("UdpRouter::transfer_connection() called but connection does not have an address.");

    auto new_itr = connect_unsafe(0, std::move(itr->second.address), params);

    // connect_unsafe inserts into m_connections, which invalidates iterators when it rehashes.
    disconnect_unsafe(m_connections.find(id));

    try_write_with_queues(new_itr->first, &new_itr->second);
  }
}

} // namespace torrent::net

#endif

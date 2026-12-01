#ifndef LIBTORRENT_NET_UDP_ROUTER_BASE_H
#define LIBTORRENT_NET_UDP_ROUTER_BASE_H

#include <deque>
#include <functional>
#include <list>
#include <limits>
#include <random>
#include <unordered_map>

#include "net/protocol_buffer.h"
#include "net/socket_datagram.h"
#include "torrent/net/fd.h"
#include "torrent/net/socket_address.h"
#include "torrent/system/callbacks.h"
#include "torrent/system/scheduler.h"
#include "torrent/utils/list_buckets.h"
#include "torrent/utils/log.h"

namespace torrent::net {

template <typename Info>
class UdpRouterBase : public SocketDatagram {
public:
  using key_type         = typename Info::key_type;
  using buffer_type      = ProtocolBuffer<2048>;
  using random_engine    = std::independent_bits_engine<std::mt19937, std::numeric_limits<key_type>::digits, key_type>;
  using prepare_func     = std::function<void(key_type, buffer_type&)>;
  using process_func     = std::function<bool(key_type, buffer_type&)>;
  using failure_func     = std::function<void(key_type, int, int)>;
  using packet_sent_func = std::function<void(key_type)>;
  using timeout_func     = std::function<bool(key_type, unsigned int)>;

  static constexpr size_t       max_retries        = 3;
  static constexpr unsigned int max_read_datagrams = 64;

  UdpRouterBase();

  void                disconnect(key_type id);
  void                try_disconnect(key_type id);

protected:
  static random_engine create_random_engine();

  struct connection_info {
    c_sa_shared_ptr      address;

    prepare_func         prepare{};
    process_func         process{};
    failure_func         failure{};
    timeout_func         timeout{};

    // Do not change the connection in this callback.
    packet_sent_func     packet_sent{};

    unsigned int         retry_count{};

    connection_info**    queue_ptr{};
    connection_info**    timeout_ptr{};
  };

  using connection_map     = std::unordered_map<key_type, connection_info>;
  using write_queue_type   = std::deque<std::pair<key_type, connection_info*>>;
  using timeout_queue_type = utils::list_buckets<std::tuple<key_type, std::chrono::seconds, connection_info*>, max_retries>;

  void                disconnect_unsafe(typename connection_map::iterator itr);
  void                disconnect_and_clear_unsafe(typename connection_map::iterator itr);
  void                disconnect_failure_unsafe(typename connection_map::iterator itr, int errno_err, int gai_err);

  int                 router_family() const { return socket_address()->sa_family; }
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
  void                event_read() override;
  void                event_write() override;
  void                event_error() override;

  system::Thread*       m_thread{};
  connection_map        m_connections;
  write_queue_type      m_write_queue;
  timeout_queue_type    m_timeout_queue;
  system::SchedulerEntry m_task_timeout;
  system::callback_id   m_resolver_callback_id;
};

} // namespace torrent::net

#endif

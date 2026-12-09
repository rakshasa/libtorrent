#ifndef LIBTORRENT_NET_UDP_ROUTER_IMPL_H
#define LIBTORRENT_NET_UDP_ROUTER_IMPL_H

#include <cassert>
#include <cerrno>

#include "net/udp_router_base.h"
#include "torrent/net/resolver.h"
#include "torrent/runtime/network_config.h"
#include "torrent/runtime/socket_manager.h"
#include "torrent/system/poll.h"
#include "torrent/system/types.h"

#define UDP_ROUTER_LOG(log_fmt, ...) \
  lt_log_print(Info::log_group, "udp-router : " log_fmt, __VA_ARGS__)

namespace torrent::net {

template <typename Info>
UdpRouterBase<Info>::UdpRouterBase()
  : m_resolver_callback_id(system::make_callback_id()) {
  m_task_timeout.slot() = [this] { receive_timeout(); };
}

template <typename Info>
typename UdpRouterBase<Info>::random_engine
UdpRouterBase<Info>::create_random_engine() {
  std::random_device rd;
  std::seed_seq      seed{rd(), rd(), rd(), rd(), rd(), rd(), rd(), rd()};

  random_engine engine;
  engine.seed(seed);

  return engine;
}

template <typename Info>
void
UdpRouterBase<Info>::open_impl(int family, uint16_t port) {
  if (is_open())
    throw internal_error("UdpRouter::open() called but router is already open.");

  if (family != AF_INET && family != AF_INET6)
    throw internal_error("UdpRouter::open() called with unsupported family.");

  m_thread = this_thread::thread();

  auto [addr, device_name] = runtime::network_config()->bind_address_for_udp_connect(family);

  if (addr == nullptr) {
    UDP_ROUTER_LOG("could not open udp router : blocked or invalid bind address : family:%s", system::sa_family_enum(family));
    return;
  }

  if (addr->sa_family != family)
    throw internal_error("UdpRouter::open() bind address family does not match requested family.");

  auto bind_address = sa_copy(addr.get());
  fd_flags open_flags = fd_flag_datagram | fd_flag_nonblock;

  if constexpr (Info::bind_port)
    sap_set_port(bind_address, port);

  if constexpr (Info::ipv6_only) {
    if (family == AF_INET6)
      open_flags |= fd_flag_v6only;
  }

  int fd = open_socket(family, open_flags, bind_address.get(), device_name);

  if (fd == -1)
    return;

  if constexpr (Info::bind_port)
    UDP_ROUTER_LOG("opened udp router : family:%s bind_address:%s", system::sa_family_enum(family), sa_pretty_str(bind_address.get()).c_str());

  register_socket(fd, std::move(bind_address), device_name);

  if constexpr (!Info::bind_port)
    UDP_ROUTER_LOG("opened udp router : family:%s bind_address:%s", system::sa_family_enum(family), sa_pretty_str(addr.get()).c_str());
}

template <typename Info>
void
UdpRouterBase<Info>::close() {
  if (!is_open())
    return;

  close_socket();

  if constexpr (Info::cancel_on_close) {
    while (!m_connections.empty())
      disconnect_failure_unsafe(m_connections.begin(), ECANCELED, 0);

    m_write_queue.clear();
    m_timeout_queue.clear();
  }

  UDP_ROUTER_LOG("closed udp router", 0);
}

template <typename Info>
void
UdpRouterBase<Info>::updated_network_config(int family) {
  assert(m_thread == this_thread::thread());

  auto [bind_address, device_name] = runtime::network_config()->bind_address_for_udp_connect(family);

  if (bind_address == nullptr) {
    UDP_ROUTER_LOG("closing udp router due to invalid or blocked bind address : family:%s", system::sa_family_enum(family));
    close();
    return;
  }

  if (bind_address->sa_family != family && bind_address->sa_family != AF_UNSPEC)
    throw internal_error("UdpRouter::updated_network_config() got bind address with wrong family.");

  if (sa_equal(bind_address.get(), socket_address()) && device_name == socket_device_name())
    return;

  UDP_ROUTER_LOG("udp router bind address changed : old:%s new:%s", sa_pretty_str(socket_address()).c_str(), sa_pretty_str(bind_address.get()).c_str());

  if constexpr (Info::bind_port) {
    auto port = sa_port(socket_address());

    close();

    if (port != 0)
      open_impl(family, port);
  } else {
    close();
    open_impl(family, 0);
  }
}

template <typename Info>
void
UdpRouterBase<Info>::disconnect(key_type id) {
  assert(m_thread == this_thread::thread());
  if constexpr (Info::require_nonzero_id)
    assert(id != 0);

  auto itr = m_connections.find(id);

  if (itr == m_connections.end())
    throw internal_error("UdpRouter::disconnect() called with invalid connection ID.");

  disconnect_and_clear_unsafe(itr);
}

template <typename Info>
void
UdpRouterBase<Info>::try_disconnect(key_type id) {
  assert(m_thread == this_thread::thread());
  if constexpr (Info::require_nonzero_id)
    assert(id != 0);

  auto itr = m_connections.find(id);

  if (itr == m_connections.end())
    return;

  disconnect_and_clear_unsafe(itr);
}

template <typename Info>
int
UdpRouterBase<Info>::open_socket(int family, fd_flags flags, const sockaddr* bind_address, const std::string& device_name) {
  int fd = fd_open_family(flags, family);

  if (fd == -1) {
    UDP_ROUTER_LOG("opening router failed : open failed : family:%s errno:%s", system::sa_family_enum(family), system::errno_enum_str(errno).c_str());
    return -1;
  }

  if (!device_name.empty() && !fd_bind_to_device(fd, device_name.c_str(), family)) {
    UDP_ROUTER_LOG("opening router failed : bind to device failed : family:%s device:%s errno:%s",
                   system::sa_family_enum(family), device_name.c_str(), system::errno_enum_str(errno).c_str());
    fd_close(fd);
    return -1;
  }

  if (!fd_bind(fd, bind_address)) {
    UDP_ROUTER_LOG("opening router failed : bind failed : family:%s bind_address:%s errno:%s",
                   system::sa_family_enum(family), sa_pretty_str(bind_address).c_str(), system::errno_enum_str(errno).c_str());
    fd_close(fd);
    return -1;
  }

  return fd;
}

template <typename Info>
void
UdpRouterBase<Info>::register_socket(int fd, sa_unique_ptr bind_address, const std::string& device_name) {
  set_file_descriptor(fd);
  set_socket_address(std::move(bind_address));
  set_socket_device_name(device_name);

  runtime::socket_manager()->register_event_or_throw(this, runtime::category_internal, [this]() {
      this_thread::poll()->open(this);
      this_thread::poll()->insert_read(this);
    });
}

template <typename Info>
void
UdpRouterBase<Info>::close_socket() {
  assert(m_thread == this_thread::thread());

  this_thread::scheduler()->erase(&m_task_timeout);

  // Check if we're running in unittests.
  if (this_thread::resolver() != nullptr && net_thread::thread() != nullptr)
    this_thread::resolver()->cancel(m_resolver_callback_id);

  runtime::socket_manager()->unregister_event_or_throw(this, [this]() {
      this_thread::poll()->remove_and_close(this);

      fd_close_and_clear(file_descriptor_ref());
      set_socket_address(sa_make_unspec());
    });
}

template <typename Info>
void
UdpRouterBase<Info>::validate_address(const c_sa_shared_ptr& address) const {
  assert(address != nullptr);

  if (address != nullptr && address->sa_family != router_family())
    throw internal_error("UdpRouter::connect() called with unsupported address family.");

  if (sa_port(address.get()) == 0)
    throw internal_error("UdpRouter::connect() called with address with port 0.");
}

template <typename Info>
unsigned int
UdpRouterBase<Info>::next_timeout_bucket() const {
  auto earliest = max_retries;

  for (unsigned int i = 0; i < max_retries; ++i) {
    if (m_timeout_queue.empty(i))
      continue;

    if (earliest == max_retries || std::get<1>(m_timeout_queue.front(i)) < std::get<1>(m_timeout_queue.front(earliest)))
      earliest = i;
  }

  return earliest;
}

template <typename Info>
void
UdpRouterBase<Info>::disconnect_unsafe(typename connection_map::iterator itr) {
  assert(itr != m_connections.end());

  if (itr->second.queue_ptr != nullptr) {
    *itr->second.queue_ptr = nullptr;
    itr->second.queue_ptr = nullptr;
  }

  clear_timeout(&itr->second);

  m_connections.erase(itr);
}

template <typename Info>
void
UdpRouterBase<Info>::disconnect_failure_unsafe(typename connection_map::iterator itr, int errno_err, int gai_err) {
  assert(itr != m_connections.end());

  auto id         = itr->first;
  auto failure_fn = std::move(itr->second.failure);

  disconnect_unsafe(itr);

  failure_fn(id, errno_err, gai_err);
}

template <typename Info>
void
UdpRouterBase<Info>::disconnect_and_clear_unsafe(typename connection_map::iterator itr) {
  assert(itr != m_connections.end());

  if (itr->second.address == nullptr) {
    assert(itr->second.queue_ptr   == nullptr);
    assert(itr->second.timeout_ptr == nullptr);

    // Indicate to resolved_hostname() that the connection has been disconnected.
    itr->second.prepare = nullptr;
    itr->second.process = nullptr;
    itr->second.failure = nullptr;
    return;
  }

  disconnect_unsafe(itr);
}

template <typename Info>
bool
UdpRouterBase<Info>::try_write_with_queues(key_type id, connection_info* info) {
  clear_timeout(info);

  int err = try_write(id, info);

  if (err == EAGAIN) {
    queue_write(id, info);
    return false;
  }

  if (err != 0)
    return false;

  queue_timeout(id, info);

  return true;
}

// Returns EAGAIN for all temporary errors.

template <typename Info>
int
UdpRouterBase<Info>::try_write(key_type id, connection_info* info) {
  if (!is_open())
    throw internal_error("UdpRouter::try_write() called but router is not open.");

  if (info->retry_count >= max_retries)
    throw internal_error("UdpRouter::try_write() called but retry_count is not 0.");

  int retries{};

  while (true) {
    int err = do_write(id, info);

    if (err == 0)
      break;

    if (err == EINTR) {
      if (++retries > 5)
        return EAGAIN;

      continue;
    }

    if (err == EAGAIN || err == EWOULDBLOCK || err == EINTR || err == ENOBUFS)
      return EAGAIN;

    // To properly handle this, try_write() returning true means we don't touch the connection again.
    if (err == EHOSTUNREACH || err == ENETUNREACH || err == EADDRNOTAVAIL || err == EINVAL || err == EACCES || err == EPERM) {
      if (err == EINVAL || err == EACCES || err == EPERM)
        UDP_ROUTER_LOG("failed to write datagram : address:%s errno:%s", sa_pretty_str(info->address.get()).c_str(), system::errno_enum_str(err).c_str());

      disconnect_failure_unsafe(m_connections.find(id), err, 0);
      return err;
    }

    UDP_ROUTER_LOG("failed to write datagram : address:%s errno:%s", sa_pretty_str(info->address.get()).c_str(), system::errno_enum_str(err).c_str());

    // TODO: Need to be handled differently.
    throw internal_error("UdpRouter::try_write() failed to write datagram : " + system::sa_family_enum_str(socket_address()->sa_family) + " : " +
                         sa_pretty_str(info->address.get()) + " : " + system::errno_enum_str(err));
  }

  if (info->packet_sent)
    info->packet_sent(id);

  return 0;
}

template <typename Info>
int
UdpRouterBase<Info>::do_write(key_type id, connection_info* info) {
  assert(info->address != nullptr);

  buffer_type buffer;

  buffer.reset();
  info->prepare(id, buffer);

  if (buffer.size_end() == 0)
    return Info::empty_write();

  auto address       = info->address.get();
  auto bytes_written = write_datagram_sa(buffer.begin(), buffer.size_end(), address);

  if (bytes_written == -1) {
    if (errno == 0)
      throw internal_error("UdpRouter::do_write() write_datagram_sa() failed with errno 0");

    return errno;
  }

  if (bytes_written != buffer.size_end()) {
    UDP_ROUTER_LOG("failed to write datagram : address:%s : only %d of %d bytes written", sa_pretty_str(address).c_str(), bytes_written, buffer.size_end());
    throw internal_error("UdpRouter::try_write() did not write entire datagram.");
  }

  Info::log_write(address, bytes_written);

  return 0;
}

template <typename Info>
void
UdpRouterBase<Info>::clear_timeout(connection_info* info) {
  if (info->timeout_ptr == nullptr)
    return;

  *info->timeout_ptr = nullptr;
  info->timeout_ptr  = nullptr;
}

template <typename Info>
void
UdpRouterBase<Info>::queue_timeout(key_type id, connection_info* info) {
  if (info->retry_count >= max_retries)
    throw internal_error("UdpRouter::queue_timeout() called for connection that has already reached max retries.");

  if (info->timeout_ptr != nullptr)
    throw internal_error("UdpRouter::queue_timeout() called for connection that is already queued for timeout.");

  auto bucket          = info->retry_count++;
  auto timeout_time    = this_thread::cached_seconds() + (bucket + 1) * 15s;
  auto earliest_bucket = next_timeout_bucket();

  if (earliest_bucket == max_retries || timeout_time < std::get<1>(m_timeout_queue.front(earliest_bucket)))
    this_thread::scheduler()->update_wait_until(&m_task_timeout, timeout_time);

  m_timeout_queue.push_back(bucket, {id, timeout_time, info});

  info->timeout_ptr = &std::get<2>(m_timeout_queue.back(bucket));
}

template <typename Info>
void
UdpRouterBase<Info>::queue_write(key_type id, connection_info* info) {
  if (info->queue_ptr != nullptr)
    throw internal_error("UdpRouter::queue_write() called for connection that is already queued for writing.");

  if (m_write_queue.empty())
    this_thread::poll()->insert_write(this);

  m_write_queue.emplace_back(id, info);

  info->queue_ptr = &m_write_queue.back().second;
}

template <typename Info>
void
UdpRouterBase<Info>::receive_timeout() {
  auto now = this_thread::cached_seconds();

  while (true) {
    auto bucket = next_timeout_bucket();

    if (bucket == max_retries)
      return;

    auto [id, timeout_time, info] = m_timeout_queue.front(bucket);

    if (timeout_time > now) {
      this_thread::scheduler()->update_wait_until(&m_task_timeout, std::get<1>(m_timeout_queue.front(bucket)));
      return;
    }

    if (info && info->timeout_ptr != &std::get<2>(m_timeout_queue.front(bucket)))
      throw internal_error("UdpRouter::receive_timeout() timeout queue entry does not match connection info.");

    m_timeout_queue.pop_front(bucket);

    if (info == nullptr)
      continue;

    if (info->failure == nullptr)
      throw internal_error("UdpRouter::receive_timeout() connection info failure callback is null.");

    info->timeout_ptr = nullptr;

    if (info->retry_count >= max_retries) {
      disconnect_failure_unsafe(m_connections.find(id), ETIMEDOUT, 0);
      continue;
    }

    if (info->timeout != nullptr && !info->timeout(id, info->retry_count)) {
      m_connections.erase(id);
      continue;
    }

    if (info->queue_ptr != nullptr)
      throw internal_error("UdpRouter::receive_timeout() connection is currently queued for writing.");

    try_write_with_queues(id, info);
  }
}

template <typename Info>
void
UdpRouterBase<Info>::process_datagram(sockaddr* address, buffer_type& buffer, int bytes_read) {
  key_type transaction_id = Info::peek_transaction_id(address, buffer);

  if (transaction_id == 0) {
    if constexpr (Info::has_unknown_callback)
      Info::invalid_datagram(address);
    return;
  }

  auto itr = m_connections.find(transaction_id);

  if (itr == m_connections.end()) {
    if constexpr (Info::has_unknown_callback)
      Info::unknown_datagram(*static_cast<typename Info::router_type*>(this), transaction_id, address, buffer, bytes_read);
    return;
  }

  if (itr->second.address == nullptr || !sa_equal(address, itr->second.address.get()))
    return;

  if constexpr (Info::has_unknown_callback)
    Info::log_received(transaction_id, address, bytes_read);

  if constexpr (Info::reentrant_process) {
    auto process = itr->second.process;

    if (process != nullptr && !process(transaction_id, buffer)) {
      auto current = m_connections.find(transaction_id);

      if (current != m_connections.end())
        disconnect_unsafe(current);
    }
  } else {
    if (!itr->second.process(transaction_id, buffer))
      disconnect_unsafe(itr);
  }
}

template <typename Info>
void
UdpRouterBase<Info>::event_read() {
  for (unsigned int count = 0; count < max_read_datagrams; ++count) {
    sa_inet_union from_sa;
    buffer_type   buffer;

    buffer.reset();

    auto bytes_read = read_datagram_sa(buffer.begin(), buffer.reserved(), &from_sa.sa, sizeof(from_sa));

    if (bytes_read == -1) {
      if (errno == EAGAIN || errno == EWOULDBLOCK)
        break;

      if (errno == EINTR)
        continue;

      UDP_ROUTER_LOG("failed to read datagram : errno:%s", system::errno_enum_str(errno).c_str());
      throw internal_error("UdpRouter::event_read() failed to read datagram: " + system::errno_enum_str(errno));
    }

    if (bytes_read == 0)
      continue;

    buffer.set_end(bytes_read);
    process_datagram(&from_sa.sa, buffer, bytes_read);
  }
}

template <typename Info>
void
UdpRouterBase<Info>::event_write() {
  while (!m_write_queue.empty()) {
    auto [id, info] = m_write_queue.front();

    if (info == nullptr) {
      m_write_queue.pop_front();
      continue;
    }

    assert(info->timeout_ptr == nullptr);

    int err = try_write(id, info);

    // EWOULDBLOCK/EINTR are returned as EAGAIN.
    if (err == EAGAIN)
      break;

    if (err != 0) {
      assert(std::get<1>(m_write_queue.front()) == nullptr);

      m_write_queue.pop_front();
      continue;
    }

    m_write_queue.pop_front();

    info->queue_ptr = nullptr;
    queue_timeout(id, info);
  }

  if (m_write_queue.empty())
    this_thread::poll()->remove_write(this);
}

template <typename Info>
void
UdpRouterBase<Info>::event_error() {
  UDP_ROUTER_LOG("socket error event triggered", 0);
  throw internal_error("UdpRouter::event_error() triggered");
}

} // namespace torrent::net

#undef UDP_ROUTER_LOG

#endif

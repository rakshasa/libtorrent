#ifndef LIBTORRENT_NET_UDP_ROUTER_IMPL_H
#define LIBTORRENT_NET_UDP_ROUTER_IMPL_H

#include <cassert>
#include <cerrno>
#include <cinttypes>

#include "net/udp_router_base.h"
#include "torrent/net/resolver.h"
#include "torrent/net/socket_address.h"
#include "torrent/runtime/network_config.h"
#include "torrent/runtime/socket_manager.h"
#include "torrent/system/callbacks.h"
#include "torrent/system/poll.h"
#include "torrent/system/types.h"
#include "torrent/utils/log.h"

#define LT_UR_LOG(log_fmt, ...) \
  lt_log_print(Info::log_group, "udp-router : " log_fmt, __VA_ARGS__)

#define LT_UR_LOG_DEBUG(log_fmt, ...) \
  do { if constexpr (Info::use_debug_logging) \
    lt_log_print(Info::log_group, "udp-router : " log_fmt, __VA_ARGS__) } while (false)

namespace torrent::net {

template <typename Info>
UdpRouterBase<Info>::UdpRouterBase()
  : m_resolver_callback_id(system::make_callback_id()),
    m_random_engine(create_random_engine()) {

  m_task_timeout.slot() = [this] { receive_timeout(); };

  if constexpr (Info::supports_unknown_callback)
    m_unknown_callback = [](auto, auto, auto&) {};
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
    LT_UR_LOG("could not open udp router : blocked or invalid bind address : family:%s", system::sa_family_enum(family));
    return;
  }

  if (addr->sa_family != family)
    throw internal_error("UdpRouter::open() bind address family does not match requested family.");

  auto     bind_address = sa_copy(addr.get());
  fd_flags open_flags   = fd_flag_datagram | fd_flag_nonblock;

  if constexpr (Info::use_bind_port)
    sap_set_port(bind_address, port);

  if constexpr (Info::use_ipv6_only) {
    if (family == AF_INET6)
      open_flags |= fd_flag_v6only;
  }

  int fd = open_socket(family, open_flags, bind_address.get(), device_name);

  if (fd == -1)
    return;

  LT_UR_LOG("opened udp router : family:%s bind_address:%s", system::sa_family_enum(family), sa_pretty_str(bind_address.get()).c_str());

  register_socket(fd, std::move(bind_address), device_name);
}

template <typename Info>
void
UdpRouterBase<Info>::close() {
  if (!is_open())
    return;

  close_socket();

  while (!m_connections.empty()) {
    auto itr = m_connections.begin();

    // Disconnected while resolving the hostname, see disconnect_and_clear_unsafe().
    if (itr->second.failure == nullptr)
      disconnect_unsafe(itr);
    else
      disconnect_failure_unsafe(itr, ECANCELED, 0);
  }

  m_write_queue.clear();
  m_timeout_queue.clear();

  LT_UR_LOG("closed udp router", 0);
}

template <typename Info>
void
UdpRouterBase<Info>::updated_network_config(int family) {
  assert(m_thread == this_thread::thread());

  auto [bind_address, device_name] = runtime::network_config()->bind_address_for_udp_connect(family);

  if (bind_address == nullptr) {
    LT_UR_LOG("closing udp router due to invalid or blocked bind address : family:%s", system::sa_family_enum(family));
    close();
    return;
  }

  if (bind_address->sa_family != family && bind_address->sa_family != AF_UNSPEC)
    throw internal_error("UdpRouter::updated_network_config() got bind address with wrong family.");

  if (sa_equal(bind_address.get(), socket_address()) && device_name == socket_device_name())
    return;

  LT_UR_LOG("udp router bind address changed : old:%s new:%s", sa_pretty_str(socket_address()).c_str(), sa_pretty_str(bind_address.get()).c_str());

  if constexpr (Info::use_bind_port) {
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
UdpRouterBase<Info>::connect_address(key_type id, c_sa_shared_ptr address, connection_params params, bool one_shot) {
  if (!is_open())
    return;

  assert(m_thread == this_thread::thread());
  validate_address(address);

  auto itr = connect_unsafe(id, std::move(address), params);

  itr->second.one_shot = one_shot;
  try_write_with_queues(itr->first, &itr->second);
}

template <typename Info>
void
UdpRouterBase<Info>::connect_hostname(const std::string& hostname, uint16_t port, connection_params params) {
  if constexpr (Info::supports_hostname) {
    if (!is_open())
      return;

    assert(m_thread == this_thread::thread());
    assert(!hostname.empty());
    assert(port != 0);

    auto [sa, sa_compatible] = sa_lookup_numeric(hostname, router_family());

    if (!sa_compatible)
      return;

    if (sa != nullptr) {
      sap_set_port(sa, port);
      connect_address(0, std::move(sa), params);
      return;
    }

    auto itr = connect_unsafe(0, nullptr, params);

    auto fn = [this, id = itr->first, port](c_sin_shared_ptr sin, int err, c_sin6_shared_ptr sin6, int err6) {
        resolved_hostname(id, port, sin, err, sin6, err6);
      };

    this_thread::resolver()->resolve_both(m_resolver_callback_id, hostname, router_family(), std::move(fn));
  }
}

template <typename Info>
typename UdpRouterBase<Info>::connection_map::iterator
UdpRouterBase<Info>::connect_unsafe(key_type id, c_sa_shared_ptr address, connection_params params) {
  assert(is_open());
  assert(address == nullptr || address->sa_family == router_family());
  assert(params.prepare);
  assert(params.failure);

  if (params.priority >= Info::write_queue_buckets)
    throw internal_error("UdpRouter::connect() called with invalid priority.");

  if constexpr (Info::supports_connected_callback) {
    assert(params.process);
    assert(params.connected);
  }

  typename connection_map::iterator itr;

  if constexpr (Info::require_external_transaction_id) {
    auto [new_itr, inserted] = m_connections.try_emplace(id, connection_info{});
    itr = new_itr;

    if (!inserted) {
      if (itr->second.address != nullptr)
        throw internal_error("UdpRouter::connect_unsafe() called with an existing connection ID that is already connected.");

      if (itr->second.prepare != nullptr || itr->second.failure != nullptr)
        throw internal_error("UdpRouter::connect_unsafe() called with an existing connection ID that has callbacks set.");
    }

  } else {
    while (true) {
      id = m_random_engine();

      if (id == 0)
        continue;

      auto [new_itr, inserted] = m_connections.try_emplace(id, connection_info{});

      if (inserted) {
        itr = new_itr;
        break;
      }
    }
  }

  itr->second.address     = std::move(address);
  itr->second.prepare     = std::move(params.prepare);
  itr->second.process     = std::move(params.process);
  itr->second.failure     = std::move(params.failure);
  itr->second.packet_sent = std::move(params.packet_sent);
  itr->second.priority    = params.priority;

  if constexpr (Info::supports_timeout_callback)
    itr->second.timeout   = std::move(params.timeout);

  if constexpr (Info::supports_connected_callback)
    params.connected(itr->first);

  return itr;
}

template <typename Info>
void
UdpRouterBase<Info>::resolved_hostname(key_type id, uint16_t port, c_sin_shared_ptr& sin, int err, c_sin6_shared_ptr& sin6, int err6) {
  auto itr = m_connections.find(id);

  if (itr == m_connections.end()) {
    LT_UR_LOG("received hostname for unknown connection : id:%" PRIx64, static_cast<uint64_t>(id));
    return;
  }

  if (itr->second.address != nullptr)
    throw internal_error("UdpRouter::resolved_hostname() called but connection already has an address.");

  if (itr->second.failure == nullptr) {
    disconnect_unsafe(itr);
    return;
  }

  auto error_fn = [this, id, itr](int err) {
      LT_UR_LOG("failed to resolve hostname : id:%" PRIx64 " error:%s", static_cast<uint64_t>(id), system::gai_enum_error(err));
      disconnect_failure_unsafe(itr, 0, err);
    };

  sa_unique_ptr sa;

  switch (router_family()) {
  case AF_INET:
    if (sin == nullptr && err == 0)
      throw internal_error("UdpRouter::resolved_hostname() sin == nullptr but err == 0");

    if (err != 0)
      return error_fn(err);

    sa = sa_copy_in(sin.get());
    break;

  case AF_INET6:
    if (sin6 == nullptr && err6 == 0)
      throw internal_error("UdpRouter::resolved_hostname() sin6 == nullptr but err6 == 0");

    if (err6 != 0)
      return error_fn(err6);

    sa = sa_copy_in6(sin6.get());
    break;

  default:
    throw internal_error("UdpRouter::resolved_hostname() called but router socket address has unsupported family.");
  };

  sap_set_port(sa, port);

  itr->second.address = std::move(sa);

  try_write_with_queues(id, &itr->second);
}

template <typename Info>
void
UdpRouterBase<Info>::disconnect(key_type id) {
  assert(m_thread == this_thread::thread());
  assert(!Info::require_nonzero_id || id != 0);

  auto itr = m_connections.find(id);

  if (itr == m_connections.end())
    throw internal_error("UdpRouter::disconnect() called with invalid connection ID.");

  disconnect_and_clear_unsafe(itr);
}

template <typename Info>
void
UdpRouterBase<Info>::try_disconnect(key_type id) {
  assert(m_thread == this_thread::thread());
  assert(!Info::require_nonzero_id || id != 0);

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
    LT_UR_LOG("opening router failed : open failed : family:%s errno:%s", system::sa_family_enum(family), system::errno_enum_str(errno).c_str());
    return -1;
  }

  if (!device_name.empty() && !fd_bind_to_device(fd, device_name.c_str(), family)) {
    LT_UR_LOG("opening router failed : bind to device failed : family:%s device:%s errno:%s",
              system::sa_family_enum(family), device_name.c_str(), system::errno_enum_str(errno).c_str());
    fd_close(fd);
    return -1;
  }

  if (!fd_bind(fd, bind_address)) {
    LT_UR_LOG("opening router failed : bind failed : family:%s bind_address:%s errno:%s",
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

  if (!m_write_queue.empty()) {
    queue_write(id, info);
    return false;
  }

  int err = try_write(id, info);

  if (err == EAGAIN) {
    queue_write(id, info);
    return false;
  }

  if (err != 0)
    return false;

  if (info->one_shot)
    disconnect_unsafe(m_connections.find(id));
  else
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
    //
    // The socket remains writable while the network interface it is bound to is missing or down, so
    // waiting for that would keep retrying at once.
    if (err == EHOSTUNREACH || err == ENETUNREACH || err == ENETDOWN || err == ENODEV ||
        err == EADDRNOTAVAIL || err == EINVAL || err == EACCES || err == EPERM) {
      if (err == EINVAL || err == EACCES || err == EPERM)
        LT_UR_LOG("failed to write datagram : address:%s errno:%s", sa_pretty_str(info->address.get()).c_str(), system::errno_enum_str(err).c_str());

      disconnect_failure_unsafe(m_connections.find(id), err, 0);
      return err;
    }

    LT_UR_LOG("failed to write datagram : address:%s errno:%s", sa_pretty_str(info->address.get()).c_str(), system::errno_enum_str(err).c_str());

    // TODO: Need to be handled differently.
    throw internal_error("UdpRouter::try_write() failed to write datagram : " + system::sa_family_enum_str(socket_address()->sa_family) + " : " +
                         sa_pretty_str(info->address.get()) + " : " + system::errno_enum_str(err));
  }

  if (info->packet_sent)
    info->packet_sent(id, info->retry_count);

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
    LT_UR_LOG("failed to write datagram : address:%s : only %d of %d bytes written", sa_pretty_str(address).c_str(), bytes_written, buffer.size_end());
    throw internal_error("UdpRouter::try_write() did not write entire datagram.");
  }

  LT_UR_LOG_DEBUG("wrote datagram : address:%s : %d bytes", sa_pretty_str(address).c_str(), bytes_written);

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

  info->queue_ptr = &m_write_queue.emplace_back(info->priority, id, info).second;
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
UdpRouterBase<Info>::process_datagram(sockaddr* address, buffer_type& buffer, [[maybe_unused]] int bytes_read) {
  // Nothing can be sent back to port 0, and connecting to it is an internal error of the caller.
  if (sa_port(address) == 0) {
    LT_UR_LOG_DEBUG("dropped datagram that cannot be answered : bytes:%d address:%s", bytes_read, sa_pretty_str(address).c_str());
    return;
  }

  key_type transaction_id = Info::peek_transaction_id(address, buffer);

  if (transaction_id == 0) {
    LT_UR_LOG_DEBUG("received datagram with invalid transaction ID : address:%s", sa_pretty_str(address).c_str());
    return;
  }

  auto itr = m_connections.find(transaction_id);

  if (itr == m_connections.end()) {
    LT_UR_LOG_DEBUG("received unknown datagram : id:%" PRIx64 " bytes:%d address:%s", static_cast<uint64_t>(transaction_id), bytes_read, sa_pretty_str(address).c_str());

    if constexpr (Info::supports_unknown_callback)
      m_unknown_callback(transaction_id, address, buffer);

    return;
  }

  if (itr->second.address == nullptr || !sa_equal(address, itr->second.address.get()))
    return;

  LT_UR_LOG_DEBUG("received datagram : id:%" PRIx64 " bytes:%d address:%s", static_cast<uint64_t>(transaction_id), bytes_read, sa_pretty_str(address).c_str());

  if constexpr (Info::use_reentrant_process) {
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

      LT_UR_LOG("failed to read datagram : errno:%s", system::errno_enum_str(errno).c_str());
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
    auto bucket     = m_write_queue.next_index();
    auto [id, info] = m_write_queue.front(bucket);

    if (info == nullptr) {
      m_write_queue.pop_front(bucket);
      continue;
    }

    assert(info->timeout_ptr == nullptr);

    int err = try_write(id, info);

    // EWOULDBLOCK/EINTR are returned as EAGAIN.
    if (err == EAGAIN)
      break;

    if (err != 0) {
      assert(std::get<1>(m_write_queue.front(bucket)) == nullptr);

      m_write_queue.pop_front(bucket);
      continue;
    }

    m_write_queue.pop_front(bucket);

    info->queue_ptr = nullptr;

    if (info->one_shot)
      disconnect_unsafe(m_connections.find(id));
    else
      queue_timeout(id, info);
  }

  if (m_write_queue.empty())
    this_thread::poll()->remove_write(this);
}

template <typename Info>
void
UdpRouterBase<Info>::event_error() {
  LT_UR_LOG("socket error event triggered", 0);
  throw internal_error("UdpRouter::event_error() triggered");
}

} // namespace torrent::net


#endif

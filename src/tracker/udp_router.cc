#include "config.h"

#include "tracker/udp_router.h"
#include "net/udp_router_impl.h"

#include <algorithm>
#include <cassert>
#include <iterator>
#include <netdb.h>

#include "torrent/net/fd.h"
#include "torrent/net/resolver.h"
#include "torrent/net/socket_address.h"
#include "torrent/runtime/network_config.h"
#include "torrent/runtime/socket_manager.h"
#include "torrent/system/callbacks.h"
#include "torrent/system/poll.h"
#include "torrent/system/types.h"
#include "torrent/utils/log.h"

namespace torrent::tracker {

int
UdpRouter::try_write(key_type id, connection_info* info) {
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
        LT_LOG("failed to write datagram : address:%s errno:%s", sa_pretty_str(info->address.get()).c_str(), system::errno_enum_str(err).c_str());

      disconnect_failure_unsafe(m_connections.find(id), err, 0);
      return err;
    }

    LT_LOG("failed to write datagram : address:%s errno:%s", sa_pretty_str(info->address.get()).c_str(), system::errno_enum_str(err).c_str());

    // TODO: Need to be handled differently.
    throw internal_error("UdpRouter::try_write() failed to write datagram : " + system::sa_family_enum_str(socket_address()->sa_family) + " : " +
                         sa_pretty_str(info->address.get()) + " : " + system::errno_enum_str(err));
  }

  if (info->packet_sent)
    info->packet_sent(id);

  return 0;
}

int
UdpRouter::do_write(key_type id, connection_info* info) {
  assert(info->address != nullptr);

  buffer_type buffer;

  buffer.reset();
  info->prepare(id, buffer);

  if (buffer.size_end() == 0)
    throw internal_error("UdpRouter::do_write() prepare function did not write any data.");

  auto address       = info->address.get();
  auto bytes_written = write_datagram_sa(buffer.begin(), buffer.size_end(), address);

  if (bytes_written == -1) {
    if (errno == 0)
      throw internal_error("UdpRouter::do_write() write_datagram_sa() failed with errno 0");

    return errno;
  }

  if (bytes_written != buffer.size_end()) {
    LT_LOG("failed to write datagram : address:%s : only %d of %d bytes written", sa_pretty_str(address).c_str(), bytes_written, buffer.size_end());
    throw internal_error("UdpRouter::try_write() did not write entire datagram.");
  }

  return 0;
}

void
UdpRouter::clear_timeout(connection_info* info) {
  if (info->timeout_ptr == nullptr)
    return;

  *info->timeout_ptr = nullptr;
  info->timeout_ptr  = nullptr;
}

void
UdpRouter::queue_timeout(key_type id, connection_info* info) {
  if (info->timeout_ptr != nullptr)
    throw internal_error("UdpRouter::queue_timeout() called for connection that is already queued for timeout.");

  auto retry_count  = ++info->retry_count;
  auto timeout_time = this_thread::cached_seconds() + retry_count * 15s;
  auto earliest = next_timeout_bucket();
  bool reschedule = earliest == max_retries || timeout_time < std::get<1>(m_timeout_queue.front(earliest));

  // Deadlines within each retry bucket are ordered by send time.
  auto bucket = retry_count - 1;
  m_timeout_queue.push_back(bucket, {id, timeout_time, info});
  info->timeout_ptr = &std::get<2>(m_timeout_queue.back(bucket));

  if (reschedule)
    this_thread::scheduler()->update_wait_until(&m_task_timeout, timeout_time);
}

size_t
UdpRouter::next_timeout_bucket() const {
  size_t earliest = max_retries;

  for (size_t i = 0; i < max_retries; ++i)
    if (!m_timeout_queue.empty(i) &&
        (earliest == max_retries || std::get<1>(m_timeout_queue.front(i)) < std::get<1>(m_timeout_queue.front(earliest))))
      earliest = i;

  return earliest;
}

void
UdpRouter::queue_write(key_type id, connection_info* info) {
  if (info->queue_ptr != nullptr)
    throw internal_error("UdpRouter::queue_write() called for connection that is already queued for writing.");

  if (m_write_queue.empty())
    this_thread::poll()->insert_write(this);

  m_write_queue.emplace_back(id, info);

  info->queue_ptr = &m_write_queue.back().second;
}

UdpRouter::key_type
UdpRouter::peek_transaction_id(buffer_type& buffer) const {
  if (buffer.size_end() < 8)
    return 0;

  buffer.read_32();

  key_type transaction_id = buffer.read_32();

  buffer.reset_position();
  return transaction_id;
}

void
UdpRouter::receive_timeout() {
  auto now = this_thread::cached_seconds();

  for (auto bucket = next_timeout_bucket(); bucket != max_retries; bucket = next_timeout_bucket()) {
    auto [id, timeout_time, info] = m_timeout_queue.front(bucket);

    if (timeout_time > now)
      break;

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

    if (info->queue_ptr != nullptr)
      throw internal_error("UdpRouter::receive_timeout() connection is currently queued for writing.");

    try_write_with_queues(id, info);
  }

  auto bucket = next_timeout_bucket();
  if (bucket != max_retries)
    this_thread::scheduler()->update_wait_until(&m_task_timeout, std::get<1>(m_timeout_queue.front(bucket)));
}

void
UdpRouter::event_read() {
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

      LT_LOG("failed to read datagram : errno:%s", system::errno_enum_str(errno).c_str());
      throw internal_error("UdpRouter::event_read() failed to read datagram: " + system::errno_enum_str(errno));
    }

    if (bytes_read == 0)
      continue;

    buffer.set_end(bytes_read);

    key_type transaction_id = peek_transaction_id(buffer);

    if (transaction_id == 0) {
      // LT_LOG("received datagram with invalid transaction ID : address:%s", sa_pretty_str(&from_sa.sa).c_str());
      continue;
    }

    // It's quicker to do transaction-id lookup and then verify the address.
    auto itr = m_connections.find(transaction_id);

    if (itr == m_connections.end()) {
      // LT_LOG("received datagram with unknown transaction ID : address:%s transaction_id:%" PRIx32, sa_pretty_str(&from_sa.sa).c_str(), transaction_id);
      continue;
    }

    // While the id is random, the tracker can still send brute-force it so check that we're did not
    // disconnect before hostname resolved.
    if (itr->second.address == nullptr)
      continue;

    if (!sa_equal(&from_sa.sa, itr->second.address.get()))
      continue;

    if (!itr->second.process(transaction_id, buffer))
      disconnect_unsafe(itr);
  }
}

void
UdpRouter::event_write() {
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

void
UdpRouter::event_error() {
  LT_LOG("socket error event triggered", 0);
  throw internal_error("UdpRouter::event_error() triggered");
}

} // namespace torrent::tracker

template class torrent::net::UdpRouterBase<torrent::tracker::UdpRouterInfo>;

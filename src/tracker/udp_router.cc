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
UdpRouterInfo::empty_write() {
  throw internal_error("UdpRouter::do_write() prepare function did not write any data.");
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

  auto insert_pos = std::upper_bound(m_timeout_queue.begin(), m_timeout_queue.end(), timeout_time,
                                     [](auto time, const auto& entry) { return time < std::get<1>(entry); });
  bool was_empty = m_timeout_queue.empty();
  bool is_first = insert_pos == m_timeout_queue.begin();

  auto timeout_itr = m_timeout_queue.emplace(insert_pos, id, timeout_time, info);
  info->timeout_ptr = &std::get<2>(*timeout_itr);

  if (was_empty)
    this_thread::scheduler()->wait_until(&m_task_timeout, timeout_time);
  else if (is_first)
    this_thread::scheduler()->update_wait_until(&m_task_timeout, timeout_time);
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

} // namespace torrent::tracker

template class torrent::net::UdpRouterBase<torrent::tracker::UdpRouterInfo>;

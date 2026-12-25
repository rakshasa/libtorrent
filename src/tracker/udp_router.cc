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

UdpRouterInfo::key_type
UdpRouterInfo::peek_transaction_id(const sockaddr*, ProtocolBuffer<2048>& buffer) {
  if (buffer.size_end() < 8)
    return 0;

  buffer.read_32();

  key_type transaction_id = buffer.read_32();

  buffer.reset_position();
  return transaction_id;
}

} // namespace torrent::tracker

template class torrent::net::UdpRouterBase<torrent::tracker::UdpRouterInfo>;

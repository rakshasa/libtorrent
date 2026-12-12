#include "config.h"

#include "tracker/tracker_udp.h"

#include <cerrno>

#include "net/address_list.h"
#include "torrent/net/resolver.h"
#include "torrent/runtime/network_config.h"
#include "torrent/runtime/runtime.h"
#include "torrent/system/types.h"
#include "torrent/utils/log.h"
#include "torrent/utils/option_strings.h"
#include "tracker/thread_tracker.h"
#include "tracker/udp_router.h"

#define LT_LOG(log_fmt, ...)                                            \
  lt_log_print_hash(LOG_TRACKER_REQUESTS, info().info_hash, "%p : tracker_udp : " log_fmt, static_cast<TrackerWorker*>(this), __VA_ARGS__);

#define LT_LOG_DUMP(log_dump_data, log_dump_size, log_fmt, ...)         \
  lt_log_print_hash_dump(LOG_TRACKER_DUMP, log_dump_data, log_dump_size, info().info_hash, \
                         "%p : tracker_udp : " log_fmt, static_cast<TrackerWorker*>(this), __VA_ARGS__);

namespace torrent::tracker {

TrackerUdp::TrackerUdp(const TrackerInfo& raw_info, int flags) :
  TrackerWorker(raw_info, flags) {

  if (info().key == 0)
    throw internal_error("TrackerUdp cannot be created with key 0.");

  auto [hostname, port] = net::parse_uri_host_port(info().url);

  m_hostname = std::move(hostname);
  m_port     = port;
}

tracker_enum
TrackerUdp::type() const {
  return TRACKER_UDP;
}

void
TrackerUdp::send_event(tracker::TrackerParams params, tracker::TrackerState::event_enum new_state) {
  LT_LOG("sending event : state:%s url:%s", option_to_c_str_or_throw(OPTION_TRACKER_EVENT, new_state), info().url.c_str());

  close_directly();

  if (runtime::is_quick_shutting_down())
    return update_requesting_state();

  lock_and_set_latest_event(new_state);

  if (m_hostname.empty())
    return handle_setup_error("cannot send tracker event, hostname is empty");

  if (m_port == 0)
    return handle_setup_error("cannot send tracker event, port is 0");

  m_params     = params;
  m_send_state = new_state;

  connect_family(AF_INET);
  connect_family(AF_INET6);

  LT_LOG("started announce : state:%s url:%s inet_tx:%u inet6_tx:%u",
         option_to_c_str_or_throw(OPTION_TRACKER_EVENT, new_state), info().url.c_str(),
         m_inet_state.transaction_id, m_inet6_state.transaction_id);

  if (m_inet_state.transaction_id == 0 && m_inet6_state.transaction_id == 0)
    return handle_setup_error("cannot send tracker event, no available network protocol(s)");

  update_requesting_state();
}

void
TrackerUdp::send_scrape([[maybe_unused]] tracker::TrackerParams params) {
  throw internal_error("Tracker type UDP does not support scrape.");
}

void
TrackerUdp::close() {
  LT_LOG("closing event : state:%s url:%s", option_to_c_str_or_throw(OPTION_TRACKER_EVENT, state().latest_event()), info().url.c_str());

  close_directly();
  update_requesting_state();
}

void
TrackerUdp::close_directly() {
  if (m_inet_state.transaction_id != 0)
    ThreadTracker::thread_tracker()->udp_inet_router()->disconnect(m_inet_state.transaction_id);

  if (m_inet6_state.transaction_id != 0)
    ThreadTracker::thread_tracker()->udp_inet6_router()->disconnect(m_inet6_state.transaction_id);

  m_inet_state  = family_state{};
  m_inet6_state = family_state{};
  m_disownable  = false;
}

void
TrackerUdp::cleanup() {
  LT_LOG("cleaning up : state:%s url:%s", option_to_c_str_or_throw(OPTION_TRACKER_EVENT, state().latest_event()), info().url.c_str());

  close_directly();
  remove_events();

  auto guard = lock_guard();
  state().m_flags |= tracker::TrackerState::flag_deleted;
  state().m_flags &= ~tracker::TrackerState::flag_requesting;
  state().m_flags &= ~tracker::TrackerState::flag_starting_request;
}

void
TrackerUdp::reset_family_with_error(int family, const std::string& msg) {
  // Don't clear packet_sent to ensure disownable flag remains set.
  switch (family) {
  case AF_INET:
    m_inet_state.error_message = msg;

    if (m_inet_state.transaction_id == 0)
      return; // TODO: Should we throw?

    m_inet_state.transaction_id = 0;
    m_inet_state.connection_id  = 0;
    break;
  case AF_INET6:
    m_inet6_state.error_message = msg;

    if (m_inet6_state.transaction_id == 0)
      return; // TODO: Should we throw?

    m_inet6_state.transaction_id = 0;
    m_inet6_state.connection_id  = 0;
    break;
  default:
    throw internal_error("TrackerUdp::reset_family_with_error() called with invalid address family.");
  }

  if (m_inet_state.transaction_id != 0 || m_inet6_state.transaction_id != 0)
    return;

  LT_LOG("closing with error : hostname:%s port:%u : %s", m_hostname.c_str(), m_port, msg.c_str());

  remove_events();
  update_requesting_state();

  auto& last_msg = family == AF_INET ? m_inet6_state.error_message : m_inet_state.error_message;

  m_slot_failure(generate_error_message(family, msg, last_msg));
}

void
TrackerUdp::update_requesting_state() {
  auto guard = lock_guard();

  state().m_flags &= ~tracker::TrackerState::flag_starting_request;

  if (m_inet_state.transaction_id != 0 || m_inet6_state.transaction_id != 0)
    state().m_flags |= tracker::TrackerState::flag_requesting;
  else
    state().m_flags &= ~tracker::TrackerState::flag_requesting;

  if (state().latest_event() == tracker::TrackerState::EVENT_STOPPED && (m_disownable || m_inet_state.packet_sent || m_inet6_state.packet_sent))
    state().m_flags |= tracker::TrackerState::flag_disownable;
  else
    state().m_flags &= ~tracker::TrackerState::flag_disownable;
}

tracker::UdpRouter*
TrackerUdp::router_for_family(int family) {
  switch (family) {
  case AF_INET:
    return ThreadTracker::thread_tracker()->udp_inet_router();
  case AF_INET6:
    return ThreadTracker::thread_tracker()->udp_inet6_router();
  default:
    throw internal_error("TrackerUdp::router_for_family() called with invalid address family.");
  }
}

TrackerUdp::family_state&
TrackerUdp::state_for_family(int family) {
  switch (family) {
  case AF_INET:
    return m_inet_state;
  case AF_INET6:
    return m_inet6_state;
  default:
    throw internal_error("TrackerUdp::state_for_family() called with invalid address family.");
  }
}

void
TrackerUdp::connect_family(int family) {
  if (state_for_family(family).transaction_id != 0)
    throw internal_error("TrackerUdp::connect_family() called but transaction id is not 0.");

  auto params = tracker::UdpRouter::connection_params{
    [this, family](auto id, auto& buffer)               { prepare_connect(family, id, buffer); },
    [this, family](auto id, auto& buffer)               { return process_connect(family, id, buffer); },
    [this, family](auto id, int errno_err, int gai_err) { handle_udp_error(family, id, errno_err, gai_err); },
    [this, family](auto id)                             { state_for_family(family).transaction_id = id; },
    nullptr,
  };

  if (m_send_state == tracker::TrackerState::EVENT_STOPPED)
    params.timeout = [this, family](auto id, auto) { return process_stopped_connect_timeout(family, id); };

  router_for_family(family)->connect(m_hostname, m_port, params);
}

// The stopped event is let go after the first connect timeout, so slow or unresponsive trackers
// don't hold the shutdown. The connect is still retried.
bool
TrackerUdp::process_stopped_connect_timeout(int family, [[maybe_unused]] uint32_t id) {
  LT_LOG("stopped event connect timed out : family:%s hostname:%s port:%u",
         system::sa_family_enum(family), m_hostname.c_str(), m_port);

  m_disownable = true;

  update_requesting_state();
  return true;
}

int
TrackerUdp::process_header(int family, uint32_t action, buffer_type& buffer) {
  if (buffer.size_end() < 8)
    return 0;

  uint32_t read_action    = buffer.read_32();
  uint32_t transaction_id = buffer.read_32();

  if (transaction_id != state_for_family(family).transaction_id)
    return 0;

  if (read_action == 3) {
    process_error(family, transaction_id, buffer);
    return -1;
  }

  if (read_action != action)
    return 0;

  return 1;
}

void
TrackerUdp::prepare_connect(int family, uint32_t id, buffer_type& buffer) {
  if (state_for_family(family).transaction_id == 0)
    throw internal_error("TrackerUdp::prepare_connect() called but transaction id is 0.");

  if (id != state_for_family(family).transaction_id)
    throw internal_error("TrackerUdp::prepare_connect() called with wrong transaction id.");

  buffer.write_64(magic_connection_id);
  buffer.write_32(0);
  buffer.write_32(id);

  LT_LOG_DUMP(buffer.begin(), buffer.size_end(), "prepare connect : family:%s id:%" PRIx32, system::sa_family_enum(family), id);
}

bool
TrackerUdp::process_connect(int family, uint32_t id, buffer_type& buffer) {
  LT_LOG_DUMP(buffer.begin(), buffer.size_end(), "process connect : family:%s id:%" PRIx32, system::sa_family_enum(family), id);

  switch (process_header(family, 0, buffer)) {
  case -1:
    return false;
  case 0:
    return true;
  };

  if (buffer.size_end() < 16)
    return handle_parse_error(family, id, "invalid connect response size");

  state_for_family(family).connection_id = buffer.read_64();

  if (state_for_family(family).connection_id == 0)
    return handle_parse_error(family, id, "connection id is 0");

  auto params = tracker::UdpRouter::connection_params{
    [this, family](auto id, auto& buffer)               { prepare_announce(family, id, buffer); },
    [this, family](auto id, auto& buffer)               { return process_announce(family, id, buffer); },
    [this, family](auto id, int errno_err, int gai_err) { handle_udp_error(family, id, errno_err, gai_err); },
    [this, family](auto id)                             { state_for_family(family).transaction_id = id; },
    [this, family](auto id)                             { process_announce_packet_sent(family, id); },
  };

  router_for_family(family)->transfer(id, params);
  return true;
}

void
TrackerUdp::prepare_announce(int family, uint32_t id, buffer_type& buffer) {
  if (state_for_family(family).transaction_id == 0)
    throw internal_error("TrackerUdp::prepare_announce() called but transaction id is 0.");

  if (id != state_for_family(family).transaction_id)
    throw internal_error("TrackerUdp::prepare_announce() called with wrong transaction id.");

  buffer.write_64(state_for_family(family).connection_id);
  buffer.write_32(1);
  buffer.write_32(state_for_family(family).transaction_id);

  buffer.write_range(info().info_hash.begin(), info().info_hash.end());
  buffer.write_range(info().local_id.begin(), info().local_id.end());

  buffer.write_64(m_params.completed_adjusted);
  buffer.write_64(m_params.download_left);
  buffer.write_64(m_params.uploaded_adjusted);
  buffer.write_32(m_send_state);

  buffer.write_32_n([family]() -> uint32_t {
      if (family != AF_INET)
        return 0;

      auto local_address = runtime::network_config()->local_inet_address();

      if (local_address == nullptr || local_address->sa_family != AF_INET)
        return 0;

      return reinterpret_cast<const sockaddr_in*>(local_address.get())->sin_addr.s_addr;
    }());

  buffer.write_32(info().key);
  buffer.write_32(m_params.numwant);

  auto local_port = runtime::network_config()->local_port_for_family(family);
  buffer.write_16(local_port != 0 ? local_port : runtime::listen_port());

  if (buffer.size_end() != 98)
    throw internal_error("TrackerUdp::prepare_announce() unexpected buffer size.");

  LT_LOG_DUMP(buffer.begin(), buffer.size_end(),
              "prepare announce : state:%s family:%s id:%" PRIx32 " up_adj:%" PRIu64 " completed_adj:%" PRIu64 " left_adj:%" PRIu64,
              option_to_c_str_or_throw(OPTION_TRACKER_EVENT, m_send_state), system::sa_family_enum(family), state_for_family(family).transaction_id,
              m_params.uploaded_adjusted, m_params.completed_adjusted, m_params.download_left);
}

bool
TrackerUdp::process_announce(int family, uint32_t id, buffer_type& buffer) {
  LT_LOG_DUMP(buffer.begin(), buffer.size_end(), "process announce : state:%s family:%s id:%" PRIx32,
              option_to_c_str_or_throw(OPTION_TRACKER_EVENT, m_send_state), system::sa_family_enum(family), id);

  switch (process_header(family, 1, buffer)) {
  case -1:
    return false;
  case 0:
    return true;
  };

  if (buffer.size_end() < 20)
    return handle_parse_error(family, id, "invalid announce response size");

  {
    auto guard = lock_guard();

    state().set_normal_interval(buffer.read_32() * 1s);
    state().set_min_interval(tracker::TrackerState::default_min_interval);

    state().m_scrape_incomplete = buffer.read_32(); // leechers
    state().m_scrape_complete   = buffer.read_32(); // seeders

    state().add_scrape_request(this_thread::cached_seconds());
  }

  AddressList l;

  // TODO: This might not handle IPv4-mapped IPv6 addresses correctly.

  switch (family) {
  case AF_INET:
    std::copy(reinterpret_cast<const SocketAddressCompact*>(buffer.position()),
              reinterpret_cast<const SocketAddressCompact*>(buffer.end() - buffer.remaining() % sizeof(SocketAddressCompact)),
              std::back_inserter(l));

    m_inet_state.transaction_id = 0;
    m_inet_state.connection_id  = 0;
    break;

  case AF_INET6:
    std::copy(reinterpret_cast<const SocketAddressCompact6*>(buffer.position()),
              reinterpret_cast<const SocketAddressCompact6*>(buffer.end() - buffer.remaining() % sizeof(SocketAddressCompact6)),
              std::back_inserter(l));

    m_inet6_state.transaction_id = 0;
    m_inet6_state.connection_id  = 0;
    break;

  default:
    throw internal_error("TrackerUdp::process_announce_output() m_current_address is not inet or inet6.");
  }

  if (m_inet_state.transaction_id != 0 || m_inet6_state.transaction_id != 0) {
    LT_LOG("received announce response : family:%s hostname:%s port:%u peers:%zu", system::sa_family_enum(family), m_hostname.c_str(), m_port, l.size());

    m_slot_new_peers(std::move(l));
    return false;
  }

  LT_LOG("received announce success : family:%s hostname:%s port:%u peers:%zu", system::sa_family_enum(family), m_hostname.c_str(), m_port, l.size());

  remove_events();
  update_requesting_state();

  m_slot_success(std::move(l));

  return false;
}

void
TrackerUdp::process_announce_packet_sent(int family, [[maybe_unused]] uint32_t id) {
  state_for_family(family).packet_sent = true;

  {
    auto guard = lock_guard();

    if (state().latest_event() == tracker::TrackerState::EVENT_STOPPED)
      state().m_flags |= tracker::TrackerState::flag_disownable;
  }
}

void
TrackerUdp::process_error(int family, [[maybe_unused]] uint32_t id, buffer_type& buffer) {
  std::string msg(buffer.position(), buffer.end());

  if (msg.empty())
    msg = "empty error message";

  reset_family_with_error(family, "tracker message: " + msg);
}

void
TrackerUdp::handle_setup_error(const std::string& msg) {
  LT_LOG("setup error : hostname:%s port:%u : %s", m_hostname.c_str(), m_port, msg.c_str());

  if (m_inet_state.transaction_id != 0 || m_inet6_state.transaction_id != 0)
    throw internal_error("TrackerUdp::handle_setup_error() called but inet/inet6 transaction id is not 0.");

  remove_events();
  update_requesting_state();

  m_slot_failure(msg);
}

bool
TrackerUdp::handle_parse_error(int family, [[maybe_unused]] uint32_t id, const std::string& msg) {
  reset_family_with_error(family, "parse error: " + msg);
  return false;
}

void
TrackerUdp::handle_udp_error(int family, [[maybe_unused]] uint32_t id, int errno_err, int gai_err) {
  if (errno_err == ECANCELED && runtime::is_quick_shutting_down()) {
    state_for_family(family) = family_state{};
    return update_requesting_state();
  }

  std::string msg = "network error: ";

  // TODO: Add flag to reset_family_with_error() to indicate the error is low-siginificance if it's
  // gai, so we show the other.

  if (errno_err != 0)
    msg += system::errno_enum(errno_err);
  else if (gai_err != 0)
    msg += system::gai_enum_error(gai_err);
  else
    msg += "unknown error";

  reset_family_with_error(family, msg);
}


} // namespace torrent

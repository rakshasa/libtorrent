#include "config.h"

#include "test_udp_router.h"

#include <cerrno>
#include <limits>
#include <netinet/in.h>
#include <random>
#include <string>
#include <sys/socket.h>
#include <type_traits>
#include <unistd.h>

#include "torrent/exceptions.h"
#include "torrent/net/socket_address.h"
#include "torrent/runtime/network_config.h"
#include "tracker/udp_router.h"

CPPUNIT_TEST_SUITE_NAMED_REGISTRATION(test_udp_router, "tracker");

using namespace torrent::tracker;

namespace {

// Mirrors the construction in udp_router.cc, which is not reachable from here.
UdpRouter::random_engine
make_random_engine() {
  std::random_device rd;
  std::seed_seq      seed{rd(), rd(), rd(), rd(), rd(), rd(), rd(), rd()};

  UdpRouter::random_engine engine;
  engine.seed(seed);

  return engine;
}

// A loopback socket that never answers.
struct silent_tracker {
  silent_tracker() {
    sockaddr_in sin{};
    sin.sin_family      = AF_INET;
    sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    socklen_t len = sizeof(sin);

    fd = ::socket(AF_INET, SOCK_DGRAM, 0);
    CPPUNIT_ASSERT(fd != -1);
    CPPUNIT_ASSERT(::bind(fd, reinterpret_cast<sockaddr*>(&sin), sizeof(sin)) == 0);
    CPPUNIT_ASSERT(::getsockname(fd, reinterpret_cast<sockaddr*>(&sin), &len) == 0);

    address = torrent::sa_copy_in(&sin);
  }

  ~silent_tracker() { ::close(fd); }

  int                      fd;
  torrent::c_sa_shared_ptr address;
};

struct request {
  UdpRouter::connection_params params() {
    return {
      [this](auto, auto& buffer) { buffer.write_64(0x41727101980); buffer.write_32(0); buffer.write_32(1); writes++; },
      [](auto, auto&)            { return true; },
      [this](auto, int err, int) { error = err; },
      [this](auto new_id)        { id = new_id; },
      nullptr,
    };
  }

  UdpRouter::key_type id{};
  int                 writes{};
  int                 error{};
};

} // namespace

// Transaction ids are the only thing separating a tracker's own responses from
// responses forged for a different tracker, so one observed id must not give up
// the ids that follow it. That rules out any engine whose state is small enough
// to search.
void
test_udp_router::test_random_engine_state() {
  using base_type = std::remove_cvref_t<decltype(std::declval<UdpRouter::random_engine&>().base())>;

  CPPUNIT_ASSERT(base_type::state_size * base_type::word_size >= 256);
}

// Two routers in the same process must not issue the same sequence, which they
// would if the engine were seeded from a fixed or near-fixed value.
void
test_udp_router::test_random_engine_seeding() {
  auto first  = make_random_engine();
  auto second = make_random_engine();

  bool differs = false;

  for (int i = 0; i < 8; i++)
    differs = differs || first() != second();

  CPPUNIT_ASSERT(differs);
}

void
test_udp_router::test_close_cancels_connections() {
  silent_tracker tracker;
  UdpRouter      router;
  request        req;

  router.open(AF_INET);
  router.connect(tracker.address, req.params());

  CPPUNIT_ASSERT(router.has_connection_id(req.id));
  CPPUNIT_ASSERT_EQUAL(1, req.writes);

  router.close();

  CPPUNIT_ASSERT(!router.has_connection_id(req.id));
  CPPUNIT_ASSERT_EQUAL(ECANCELED, req.error);
}

// A request sent before the bind address changes must not keep the
// requests sent after it from timing out.
void
test_udp_router::test_reopen_times_out() {
  silent_tracker tracker;
  UdpRouter      router;
  request        before, after;

  router.open(AF_INET);
  router.connect(tracker.address, before.params());

  torrent::runtime::network_config()->set_bind_address("127.0.0.1");
  router.updated_network_config(AF_INET);
  router.connect(tracker.address, after.params());

  for (auto seconds : {15, 30, 45}) {
    m_main_thread->test_add_cached_time(std::chrono::seconds(seconds));
    m_main_thread->test_process_events_without_cached_time();
  }

  CPPUNIT_ASSERT_EQUAL(3, after.writes);
  CPPUNIT_ASSERT_EQUAL(ETIMEDOUT, after.error);
  CPPUNIT_ASSERT(!router.has_connection_id(after.id));

  router.close();
}

void
test_udp_router::test_close_with_resolving_disconnected() {
  UdpRouter router;
  request   req;

  router.open(AF_INET);
  router.connect("tracker.invalid", 6969, req.params());
  router.disconnect(req.id);

  CPPUNIT_ASSERT_NO_THROW(router.close());
  CPPUNIT_ASSERT(!router.has_connection_id(req.id));
  CPPUNIT_ASSERT_EQUAL(0, req.error);
}

// The timeout callback hears each timeout before the retry, and the
// connection is retried while it returns true.
void
test_udp_router::test_timeout_callback() {
  silent_tracker tracker;
  UdpRouter      router;
  request        req;

  int          timeouts{};
  unsigned int last_retry_count{};

  auto params    = req.params();
  params.timeout = [&](auto, auto retry_count) { timeouts++; last_retry_count = retry_count; return true; };

  router.open(AF_INET);
  router.connect(tracker.address, params);

  m_main_thread->test_add_cached_time(std::chrono::seconds(14));
  m_main_thread->test_process_events_without_cached_time();

  CPPUNIT_ASSERT_EQUAL(0, timeouts);

  m_main_thread->test_add_cached_time(std::chrono::seconds(1));
  m_main_thread->test_process_events_without_cached_time();

  CPPUNIT_ASSERT_EQUAL(1, timeouts);
  CPPUNIT_ASSERT_EQUAL(1u, last_retry_count);
  CPPUNIT_ASSERT_EQUAL(2, req.writes);
  CPPUNIT_ASSERT(router.has_connection_id(req.id));

  for (auto seconds : {30, 45}) {
    m_main_thread->test_add_cached_time(std::chrono::seconds(seconds));
    m_main_thread->test_process_events_without_cached_time();
  }

  CPPUNIT_ASSERT_EQUAL(2, timeouts);
  CPPUNIT_ASSERT_EQUAL(2u, last_retry_count);
  CPPUNIT_ASSERT_EQUAL(3, req.writes);
  CPPUNIT_ASSERT_EQUAL(ETIMEDOUT, req.error);
  CPPUNIT_ASSERT(!router.has_connection_id(req.id));

  router.close();
}

// A tunnel that goes away takes its interface with it, while the socket stays bound to the index.
void
test_udp_router::test_missing_network_interface() {
#ifdef SO_BINDTOIFINDEX
  silent_tracker tracker;
  UdpRouter      router;
  request        req;

  router.open(AF_INET);

  int index = std::numeric_limits<int>::max();

  // The kernel doesn't check that there is such an interface, older ones don't have the option.
  if (::setsockopt(router.file_descriptor(), SOL_SOCKET, SO_BINDTOIFINDEX, &index, sizeof(index)) != 0) {
    router.close();
    return;
  }

  std::string thrown;

  try {
    router.connect(tracker.address, req.params());
  } catch (const torrent::internal_error& e) {
    thrown = e.what();
  }

  // It must not be left waiting for a socket that remains writable.
  bool is_waiting = router.has_connection_id(req.id);

  router.close();

  CPPUNIT_ASSERT_EQUAL(std::string(), thrown);
  CPPUNIT_ASSERT_EQUAL(1, req.writes);
  CPPUNIT_ASSERT_EQUAL(ENODEV, req.error);
  CPPUNIT_ASSERT(!is_waiting);
#endif
}

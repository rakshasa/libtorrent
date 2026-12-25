#include "config.h"

#include "test/net/test_curl_get.h"

#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <thread>

#include "net/curl_get.h"
#include "net/curl_stack.h"
#include "test/helpers/loopback_http_server.h"
#include "torrent/exceptions.h"
#include "torrent/net/http_get.h"
#include "torrent/net/http_stack.h"
#include "torrent/runtime/socket_manager.h"

CPPUNIT_TEST_SUITE_NAMED_REGISTRATION(test_curl_get, "net");
CPPUNIT_TEST_SUITE_NAMED_REGISTRATION(test_curl_get_range, "net");

using namespace std::chrono_literals;

namespace {

using torrent::net::HttpGet;

std::string
numbered_content(size_t size) {
  std::string content;

  while (content.size() < size)
    content += std::to_string(content.size()) + " ";

  content.resize(size);
  return content;
}

// Gets a range of 'url', and pauses once 'pause_at' bytes have arrived.
class RangeRequest {
public:
  RangeRequest(TestMainThread* main_thread, const std::string& url, uint64_t offset, uint64_t length, size_t pause_at = ~size_t{});
  ~RangeRequest() { m_http_get.close_and_cancel_callbacks(torrent::main_thread::thread()); }

  // Pauses again once 'pause_at' bytes have arrived.
  void                       resume(size_t pause_at = ~size_t{});
  void                       wait_until(std::function<bool()> done);

  std::string                received() const  { auto guard = std::scoped_lock(m_mutex); return m_received; }
  bool                       is_paused() const { auto guard = std::scoped_lock(m_mutex); return m_paused; }

  const HttpGet&             http_get() const  { return m_http_get; }
  const std::optional<bool>& succeeded() const { return m_succeeded; }

private:
  HttpGet::receive_result    receive(const char* data, size_t size);

  TestMainThread*            m_main_thread;
  HttpGet                    m_http_get;
  std::optional<bool>        m_succeeded;

  mutable std::mutex         m_mutex;
  std::string                m_received;
  size_t                     m_pause_at;
  bool                       m_paused{};
};

RangeRequest::RangeRequest(TestMainThread* main_thread, const std::string& url, uint64_t offset, uint64_t length, size_t pause_at)
  : m_main_thread(main_thread),
    m_pause_at(pause_at) {

  m_http_get.reset(url, nullptr);
  m_http_get.set_range(offset, length);
  m_http_get.set_timeout(1);
  m_http_get.set_receiver([this](const char* data, size_t size) { return receive(data, size); });

  m_http_get.add_done_slot(torrent::main_thread::thread(), [this]() {
      m_succeeded = true;
    });

  m_http_get.add_failed_slot(torrent::main_thread::thread(), [this](const std::string&) {
      m_succeeded = false;
    });

  torrent::net_thread::http_stack()->start_get(m_http_get);
}

HttpGet::receive_result
RangeRequest::receive(const char* data, size_t size) {
  auto guard = std::scoped_lock(m_mutex);

  if (m_received.size() >= m_pause_at) {
    m_paused = true;
    return HttpGet::receive_result::paused;
  }

  m_received.append(data, size);
  return HttpGet::receive_result::accepted;
}

void
RangeRequest::resume(size_t pause_at) {
  {
    auto guard = std::scoped_lock(m_mutex);

    m_pause_at = pause_at;
    m_paused   = false;
  }

  m_http_get.resume();
}

void
RangeRequest::wait_until(std::function<bool()> done) {
  for (int i = 0; i < 2000 && !done(); i++) {
    std::this_thread::sleep_for(5ms);
    m_main_thread->test_process_events_without_cached_time();
  }

  CPPUNIT_ASSERT(done());
}

} // namespace

void
test_curl_get::test_start_get_after_close() {
  torrent::net::CurlStack stack(m_main_thread.get());

  auto stream   = std::make_shared<std::stringstream>();
  auto curl_get = std::make_shared<torrent::net::CurlGet>("http://127.0.0.1:1/announce", stream);

  torrent::net::CurlGet::start(curl_get, &stack);
  torrent::net::CurlGet::close_and_cancel_callbacks(curl_get, nullptr);

  CPPUNIT_ASSERT_NO_THROW(stack.start_get(curl_get));
  CPPUNIT_ASSERT(!curl_get->is_stacked());

  stack.shutdown();
}

// Adding slots must not make the CurlGet hold a reference to itself, as that would keep its url and
// its response stream alive for the lifetime of the process.
void
test_curl_get::test_slots_do_not_retain_stream() {
  std::weak_ptr<std::stringstream> weak_stream;

  {
    auto stream = std::make_shared<std::stringstream>();
    weak_stream = stream;

    torrent::net::HttpGet http_get;
    http_get.reset("http://127.0.0.1:1/announce", stream);

    http_get.add_done_slot(m_main_thread.get(), []() {});
    http_get.add_failed_slot(m_main_thread.get(), [](const std::string&) {});

    CPPUNIT_ASSERT(!weak_stream.expired());
  }

  CPPUNIT_ASSERT(weak_stream.expired());
}

// libcurl asks for a timer of zero milliseconds to open the connection of a new request.
void
test_curl_get::test_get_starts_at_once() {
  m_main_thread->test_set_cached_time(100ms);

  torrent::net::CurlStack stack(m_main_thread.get());

  auto stream   = std::make_shared<std::stringstream>();
  auto curl_get = std::make_shared<torrent::net::CurlGet>("http://127.0.0.1:1/announce", stream);

  torrent::net::CurlGet::start(curl_get, &stack);
  m_main_thread->test_process_events_without_cached_time();

  auto timeout = torrent::this_thread::scheduler()->next_timeout(10s);

  stack.shutdown();

  CPPUNIT_ASSERT(timeout <= 10ms);
}

void
test_curl_get_range::setUp() {
  TestFixtureWithMainNetTrackerThread::setUp();

  // No sockets are allowed without a maximum.
  torrent::runtime::socket_manager()->set_max_size_and_adjust(1024);
}

void
test_curl_get_range::test_receives_range() {
  auto content = numbered_content(300000);

  LoopbackHttpServer server([&](auto& request) {
      return LoopbackHttpServer::range_answer(request, content);
    });

  RangeRequest request(m_main_thread.get(), server.url() + "file", 1000, 249001);

  request.wait_until([&] { return request.succeeded().has_value(); });

  CPPUNIT_ASSERT(*request.succeeded());
  CPPUNIT_ASSERT(request.received() == content.substr(1000, 249001));
  CPPUNIT_ASSERT_EQUAL(0l, request.http_get().failed_status());

  // The range of a compressed file would be useless.
  CPPUNIT_ASSERT_EQUAL(size_t{1}, server.requests().size());
  CPPUNIT_ASSERT_EQUAL(std::string("bytes=1000-250000"), server.requests()[0].header("Range"));
  CPPUNIT_ASSERT_EQUAL(std::string(), server.requests()[0].header("Accept-Encoding"));
}

void
test_curl_get_range::test_receives_one_byte() {
  auto content = numbered_content(1000);

  LoopbackHttpServer server([&](auto& request) {
      return LoopbackHttpServer::range_answer(request, content);
    });

  RangeRequest request(m_main_thread.get(), server.url() + "file", 500, 1);

  request.wait_until([&] { return request.succeeded().has_value(); });

  CPPUNIT_ASSERT(*request.succeeded());
  CPPUNIT_ASSERT_EQUAL(content.substr(500, 1), request.received());
  CPPUNIT_ASSERT_EQUAL(std::string("bytes=500-500"), server.requests()[0].header("Range"));
}

void
test_curl_get_range::test_refuses_zero_length() {
  HttpGet http_get("http://127.0.0.1:1/file", std::make_shared<std::stringstream>());

  CPPUNIT_ASSERT_THROW(http_get.set_range(0, 0), torrent::internal_error);
  CPPUNIT_ASSERT_THROW(http_get.set_range(1000, 0), torrent::internal_error);
}

// A server without support for ranges sends the whole file with 200, and errors can have a body.
void
test_curl_get_range::test_refuses_other_answers() {
  for (auto [status, code] : {std::pair("200 OK", 200l), std::pair("404 Not Found", 404l), std::pair("503 Service Unavailable", 503l)}) {
    for (auto body : {"a body", ""}) {
      LoopbackHttpServer server([&](auto&) {
          return LoopbackHttpServer::status_answer(status, body);
        });

      RangeRequest request(m_main_thread.get(), server.url() + "file", 0, 10);

      request.wait_until([&] { return request.succeeded().has_value(); });

      CPPUNIT_ASSERT(!*request.succeeded());
      CPPUNIT_ASSERT_EQUAL(std::string(), request.received());
      CPPUNIT_ASSERT_EQUAL(code, request.http_get().failed_status());
    }
  }
}

void
test_curl_get_range::test_paused_does_not_time_out() {
  auto content = numbered_content(8 << 20);

  LoopbackHttpServer server([&](auto& request) {
      return LoopbackHttpServer::range_answer(request, content);
    });

  RangeRequest request(m_main_thread.get(), server.url() + "file", 0, content.size(), 1 << 20);

  request.wait_until([&] { return request.is_paused(); });

  auto received_size = request.received().size();

  // The timeout is one second.
  std::this_thread::sleep_for(3s);
  m_main_thread->test_process_events_without_cached_time();

  CPPUNIT_ASSERT(!request.succeeded().has_value());
  CPPUNIT_ASSERT_EQUAL(received_size, request.received().size());

  request.resume();
  request.wait_until([&] { return request.succeeded().has_value(); });

  CPPUNIT_ASSERT(*request.succeeded());
  CPPUNIT_ASSERT(request.received() == content);
}

void
test_curl_get_range::test_pauses_again() {
  auto content = numbered_content(8 << 20);

  LoopbackHttpServer server([&](auto& request) {
      return LoopbackHttpServer::range_answer(request, content);
    });

  RangeRequest request(m_main_thread.get(), server.url() + "file", 0, content.size(), 1 << 20);

  for (size_t pause_at : {2 << 20, 3 << 20, 4 << 20}) {
    request.wait_until([&] { return request.is_paused(); });
    request.resume(pause_at);
  }

  request.wait_until([&] { return request.is_paused(); });
  request.resume();
  request.wait_until([&] { return request.succeeded().has_value(); });

  CPPUNIT_ASSERT(*request.succeeded());
  CPPUNIT_ASSERT(request.received() == content);
}

void
test_curl_get_range::test_closes_while_paused() {
  auto content = numbered_content(8 << 20);

  LoopbackHttpServer server([&](auto& request) {
      return LoopbackHttpServer::range_answer(request, content);
    });

  {
    RangeRequest request(m_main_thread.get(), server.url() + "file", 0, content.size(), 1 << 20);
    request.wait_until([&] { return request.is_paused(); });
  }

  // The descriptor of the closed socket is free again.
  RangeRequest request(m_main_thread.get(), server.url() + "file", 0, 10);
  request.wait_until([&] { return request.succeeded().has_value(); });

  CPPUNIT_ASSERT(*request.succeeded());
  CPPUNIT_ASSERT(request.received() == content.substr(0, 10));
}

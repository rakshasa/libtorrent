#include "config.h"

#include "torrent/runtime/socket_manager.h"

#include "curl_stack.h"

#include <algorithm>
#include <cassert>
#include <curl/multi.h>

#include "net/curl_get.h"
#include "net/curl_socket.h"
#include "torrent/exceptions.h"
#include "torrent/system/thread.h"
#include "torrent/utils/log.h"

#define LT_LOG_GET(log_fmt, ...) \
  lt_log_print(LOG_NET_HTTP, "%p->http_get : " log_fmt, curl_get.get(), __VA_ARGS__)

#define lt_easy_setopt(handle, option, value) \
  { \
    CURLcode code = curl_easy_setopt(handle, option, value); \
    if (code != CURLE_OK) \
      throw torrent::internal_error("Error calling curl_easy_setopt(" #option "): " + std::string(curl_easy_strerror(code))); \
  }

#define lt_multi_setopt(handle, option, value) \
  { \
    CURLMcode code = curl_multi_setopt(handle, option, value); \
    if (code != CURLM_OK) \
      throw torrent::internal_error("Error calling curl_multi_setopt(" #option "): " + std::string(curl_multi_strerror(code))); \
  }

namespace torrent::net {

CurlStack::CurlStack(system::Thread* thread)
  : m_thread(thread),
    m_handle(curl_multi_init()) {

  m_task_timeout.slot() = [this]() { receive_timeout(); };

  lt_multi_setopt(m_handle, CURLMOPT_TIMERDATA, this);
  lt_multi_setopt(m_handle, CURLMOPT_TIMERFUNCTION, &CurlStack::set_timeout);
  lt_multi_setopt(m_handle, CURLMOPT_SOCKETDATA, this);
  lt_multi_setopt(m_handle, CURLMOPT_SOCKETFUNCTION, &CurlSocket::receive_socket);

  lt_multi_setopt(m_handle, CURLMOPT_MAXCONNECTS, m_max_cache_connections);
  lt_multi_setopt(m_handle, CURLMOPT_MAX_HOST_CONNECTIONS, m_max_host_connections);
  lt_multi_setopt(m_handle, CURLMOPT_MAX_TOTAL_CONNECTIONS, m_max_total_connections);
}

CurlStack::~CurlStack() {
  assert(!is_running() && "CurlStack::~CurlStack() called while still running.");
}

void
CurlStack::set_max_cache_connections(unsigned int value) {
  if (value > 1024)
    throw torrent::input_error("CurlStack::set_max_cache_connections() called with a value greater than 1024.");

  auto guard = lock_guard();

  m_max_cache_connections = value;

  lt_multi_setopt(m_handle, CURLMOPT_MAXCONNECTS, value);
}

void
CurlStack::set_max_host_connections(unsigned int value) {
  if (value > 1024)
    throw torrent::input_error("CurlStack::set_max_host_connections() called with a value greater than 1024.");

  auto guard = lock_guard();

  m_max_host_connections = value;

  lt_multi_setopt(m_handle, CURLMOPT_MAX_HOST_CONNECTIONS, value);
}

void
CurlStack::set_max_total_connections(unsigned int value) {
  if (value > torrent::runtime::SocketManager::http_max_alloc)
    throw torrent::internal_error("CurlStack::set_max_total_connections() called with a value greater than " +
                                  std::to_string(torrent::runtime::SocketManager::http_max_alloc) + ".");

  auto guard = lock_guard();

  m_max_total_connections = value;

  lt_multi_setopt(m_handle, CURLMOPT_MAX_TOTAL_CONNECTIONS, value);
}

void
CurlStack::shutdown() {
  assert(std::this_thread::get_id() == m_thread->thread_id());

  { auto guard = lock_guard();

    assert(m_running && "CurlStack::shutdown() called while not running.");
    m_running = false;
  }

  while (!base_type::empty())
    close_get(base_type::back());

  curl_multi_cleanup(m_handle);

  m_handle = nullptr;
  torrent::this_thread::scheduler()->erase(&m_task_timeout);
}

void
CurlStack::clear_requests() {
  assert(std::this_thread::get_id() == m_thread->thread_id());

  for (auto& curl_get : *this)
    curl_get->trigger_cleared_request();
}

void
CurlStack::start_get(const std::shared_ptr<CurlGet>& curl_get) {
  assert(std::this_thread::get_id() == m_thread->thread_id());

  if (curl_get == nullptr)
    throw torrent::internal_error("CurlStack::start_get() called with a null curl_get.");

  LT_LOG_GET("starting : %s", curl_get->url().c_str());

  { auto lock_main = std::unique_lock(m_mutex, std::defer_lock);
    auto lock_get  = std::unique_lock(curl_get->mutex(), std::defer_lock);

    std::lock(lock_main, lock_get);

    // TODO: Check is_running, if not return error. Do not throw internal_error.
    if (!m_running)
      throw torrent::internal_error("CurlStack::start_get() called while not running.");

    // TODO: This might cause a race condition on cleanup_unsafe while not active?
    if (!curl_get->prepare_start_unsafe(this))
      return; // CurlGet was already closed.

    if (!m_user_agent.empty())
      lt_easy_setopt(curl_get->handle_unsafe(), CURLOPT_USERAGENT, m_user_agent.c_str());

    if (!m_http_proxy.empty())
      lt_easy_setopt(curl_get->handle_unsafe(), CURLOPT_PROXY, m_http_proxy.c_str());

    if (!m_http_ca_path.empty())
      lt_easy_setopt(curl_get->handle_unsafe(), CURLOPT_CAPATH, m_http_ca_path.c_str());

    if (!m_http_ca_cert.empty())
      lt_easy_setopt(curl_get->handle_unsafe(), CURLOPT_CAINFO, m_http_ca_cert.c_str());

    lt_easy_setopt(curl_get->handle_unsafe(), CURLOPT_SSL_VERIFYHOST, m_ssl_verify_host ? 2l : 0l);
    lt_easy_setopt(curl_get->handle_unsafe(), CURLOPT_SSL_VERIFYPEER, m_ssl_verify_peer ? 1l : 0l);
    lt_easy_setopt(curl_get->handle_unsafe(), CURLOPT_DNS_CACHE_TIMEOUT, m_dns_timeout);

    base_type::push_back(curl_get);
    m_size = base_type::size();

    // Calling curl_multi_add_handle() can result in CurlSocket::receive_socket() being called,
    // which calls CurlStack::is_running().
    lock_main.unlock();

    curl_get->activate_unsafe();
  }

  ensure_timeout_scheduled();
}

void
CurlStack::close_get(const std::shared_ptr<CurlGet>& curl_get) {
  assert(std::this_thread::get_id() == m_thread->thread_id());

  bool was_active{};

  { auto guard_get = curl_get->lock_guard();

    if (!curl_get->is_prepare_canceled_unsafe()) {
      auto itr = std::find(base_type::begin(), base_type::end(), curl_get);

      if (itr == base_type::end())
        throw torrent::internal_error("CurlStack::close_get() called on a CurlGet that is not in the stack.");

      base_type::erase(itr);
      m_size = base_type::size();

      was_active = true;
    }

    curl_get->cleanup_unsafe();
  }

  LT_LOG_GET("closed : %s", was_active ? "active" : "inactive");

  curl_get->notify_closed();
}

CurlStack::base_type::iterator
CurlStack::find_curl_handle(const CURL* curl_handle) {
  auto itr = std::find_if(base_type::begin(), base_type::end(), [curl_handle](auto& curl_get) {
    return curl_get->handle_unsafe() == curl_handle;
  });

  if (itr == base_type::end())
    throw torrent::internal_error("Could not find CurlGet with the right easy_handle.");

  return itr;
}

int
CurlStack::set_timeout(void*, long timeout_ms, CurlStack* stack) {
  assert(std::this_thread::get_id() == stack->m_thread->thread_id());

  if (timeout_ms == -1)
    torrent::this_thread::scheduler()->erase(&stack->m_task_timeout);
  else
    torrent::this_thread::scheduler()->update_wait_for(&stack->m_task_timeout, std::max(std::chrono::milliseconds(timeout_ms), min_timeout));

  return 0;
}

void
CurlStack::receive_timeout() {
  assert(std::this_thread::get_id() == m_thread->thread_id());

  int count{};
  auto code = curl_multi_socket_action(m_handle, CURL_SOCKET_TIMEOUT, 0, &count);

  if (code != CURLM_OK)
    throw torrent::internal_error("CurlStack::receive_timeout() error calling curl_multi_socket_action.");

  while (process_done_handle())
    ; // Do nothing.

  if (base_type::empty()) {
    torrent::this_thread::scheduler()->erase(&m_task_timeout);
    return;
  }

  ensure_timeout_scheduled();
}

// The multi-socket API only enforces CURLOPT_TIMEOUT when libcurl is driven by socket activity or
// the timer task. If the timer is not scheduled while transfers are active (e.g. libcurl cleared
// it, or a connection through a dead proxy never produces socket events), a hung transfer would
// never time out. Guarantee the stack is polled at least every 10 seconds while non-empty.
void
CurlStack::ensure_timeout_scheduled() {
  assert(std::this_thread::get_id() == m_thread->thread_id());

  if (base_type::empty() || m_task_timeout.is_scheduled())
    return;

  long timeout_ms{};
  curl_multi_timeout(m_handle, &timeout_ms);

  std::chrono::microseconds timeout = 10s;

  if (timeout_ms >= 0)
    timeout = std::clamp<std::chrono::microseconds>(std::chrono::milliseconds(timeout_ms), min_timeout, timeout);

  torrent::this_thread::scheduler()->wait_for(&m_task_timeout, timeout);
}

// TODO: Check if curl_get is still active.

bool
CurlStack::process_done_handle() {
  int remaining_msgs{};

  CURLMsg* msg = curl_multi_info_read(m_handle, &remaining_msgs);

  if (msg == nullptr)
    return false;

  if (msg->msg != CURLMSG_DONE)
    throw torrent::internal_error("CurlStack::process_done_handle() msg->msg != CURLMSG_DONE.");

  // TODO: Search if handle is still in the stack, and if not, assume it was closed and clean up. (check is_active)

  auto itr = find_curl_handle(msg->easy_handle);

  // TODO: Lock CurlGet here, do the retry or retrieve the slots, instead of using trigger_*.

  // Strictly not needed as the following conditions will also return false if the handle is
  // closing.
  if ((*itr)->is_closing())
    return remaining_msgs != 0;

  if (msg->data.result == CURLE_COULDNT_RESOLVE_HOST && (*itr)->retry_resolve())
    return remaining_msgs != 0;

  if (msg->data.result == CURLE_OK)
    (*itr)->trigger_done();
  else
    (*itr)->trigger_failed(curl_easy_strerror(msg->data.result));

  // TODO: Should start next download here rather than in close_get.

  return remaining_msgs != 0;
}

} // namespace torrent::net

#include "config.h"

#include "net/curl_get.h"

#include <cassert>
#include <iostream>
#include <utility>
#include <curl/easy.h>

#include "net/curl_socket.h"
#include "net/curl_stack.h"
#include "torrent/exceptions.h"
#include "torrent/net/socket_address.h"
#include "torrent/runtime/network_config.h"
#include "torrent/system/callbacks.h"
#include "torrent/system/thread.h"
#include "torrent/utils/log.h"
#include "torrent/utils/uri_parser.h"
#include "torrent/utils/functional.h"

#define LT_LOG(log_fmt, ...) \
  lt_log_print(LOG_NET_HTTP, "%p->http_get : " log_fmt, this, __VA_ARGS__)

#define lt_easy_setopt(handle, option, value) \
  { \
    CURLcode code = curl_easy_setopt(handle, option, value); \
    if (code != CURLE_OK) \
      throw torrent::internal_error("Error calling curl_easy_setopt(" #option "): " + std::string(curl_easy_strerror(code))); \
  }

namespace torrent::net {

namespace {

CurlGet::receiver_type
make_stream_receiver(std::shared_ptr<std::ostream> stream) {
  if (stream == nullptr)
    return nullptr;

  return [stream = std::move(stream)](const char* data, size_t size) {
      if (stream->write(data, size).fail())
        return HttpGet::receive_result::refused;

      return HttpGet::receive_result::accepted;
    };
}

} // namespace

CurlGet::CurlGet(std::string url, std::shared_ptr<std::ostream> stream)
  : m_callback_id(system::make_callback_id()),
    m_url(std::move(url)),
    m_receiver(make_stream_receiver(std::move(stream))) {
}

CurlGet::~CurlGet() {
  // CurlStack keeps a shared_ptr to this object, so it will only be destroyed once it is removed
  // from the stack.
  assert(!is_stacked() && "CurlGet::~CurlGet called while still in the stack.");
}

int64_t
CurlGet::size_done() {
  auto guard = lock_guard();

  if (m_handle == nullptr)
    return 0;

  return size_download_unsafe();
}

int64_t
CurlGet::size_total() {
  auto guard = lock_guard();

  if (m_handle == nullptr)
    return 0;

  curl_off_t d = 0;
  curl_easy_getinfo(m_handle, CURLINFO_CONTENT_LENGTH_DOWNLOAD_T, &d);

  return d;
}

int64_t
CurlGet::size_download_unsafe() {
  if (m_handle == nullptr)
    return 0;

  curl_off_t size{};
  curl_easy_getinfo(m_handle, CURLINFO_SIZE_DOWNLOAD_T, &size);

  if (size < 0)
    return 0;

  return size;
}

void
CurlGet::reset(const std::string& url, std::shared_ptr<std::ostream> stream) {
  auto guard = lock_guard();

  if (m_was_started)
    throw torrent::internal_error("CurlGet::reset() called on a started object.");

  if (m_handle != nullptr)
    throw torrent::internal_error("CurlGet::reset() called on a stacked object.");

  m_url      = url;
  m_receiver = make_stream_receiver(std::move(stream));
}

void
CurlGet::wait_for_close() {
  std::unique_lock<std::mutex> guard(m_mutex);

  if (!m_was_closed)
    throw torrent::internal_error("CurlGet::wait_for_close() called on an object that is not closing.");

  if (m_handle != nullptr)
    m_cond_closed.wait(guard, [this] { return m_handle == nullptr; });
}

bool
CurlGet::try_wait_for_close() {
  std::unique_lock<std::mutex> guard(m_mutex);

  if (!m_was_closed)
    return false;

  if (m_handle != nullptr)
    m_cond_closed.wait(guard, [this] { return m_handle == nullptr; });

  return true;
}

void
CurlGet::set_timeout(uint32_t seconds) {
  auto guard = lock_guard();

  if (m_was_started)
    throw torrent::internal_error("CurlGet::set_timeout(...) called on a started object.");

  m_timeout = seconds;
}

void
CurlGet::set_max_file_size(uint32_t bytes) {
  auto guard = lock_guard();

  if (m_was_started)
    throw torrent::internal_error("CurlGet::set_max_file_size(...) called on a started object.");

  m_max_file_size = bytes;
}

void
CurlGet::set_initial_resolve(resolve_type type) {
  auto guard = lock_guard();

  if (m_was_started)
    throw torrent::internal_error("CurlGet::set_initial_resolve(...) called on a stacked or started object.");

  if (type == RESOLVE_NONE)
    throw torrent::internal_error("CurlGet::set_initial_resolve(...) called with RESOLVE_NONE, which is not allowed.");

  m_initial_resolve = type;
}

void
CurlGet::set_retry_resolve(resolve_type type) {
  auto guard = lock_guard();

  if (m_was_started)
    throw torrent::internal_error("CurlGet::set_retry_resolve(...) called on a stacked or started object.");

  m_retry_resolve = type;
}

void
CurlGet::set_redirect_only_http_https() {
  auto guard = lock_guard();

  if (m_was_started)
    throw torrent::internal_error("CurlGet::set_redirect_only_http_https() called on a stacked or started object.");

  m_redirect_only_http_https = true;
}

void
CurlGet::set_range(uint64_t offset, uint64_t length) {
  auto guard = lock_guard();

  if (m_was_started)
    throw torrent::internal_error("CurlGet::set_range(...) called on a started object.");

  if (length == 0)
    throw torrent::internal_error("CurlGet::set_range(...) called with a zero length.");

  m_range = std::to_string(offset) + "-" + std::to_string(offset + length - 1);
}

void
CurlGet::set_receiver(receiver_type&& receiver) {
  auto guard = lock_guard();

  if (m_was_started)
    throw torrent::internal_error("CurlGet::set_receiver(...) called on a started object.");

  m_receiver = std::move(receiver);
}

void
CurlGet::start(const std::shared_ptr<CurlGet>& curl_get, CurlStack* stack) {
  auto self = curl_get.get();

  std::unique_lock<std::mutex> guard(self->m_mutex);

  if (self->m_was_started)
    throw torrent::internal_error("CurlGet::start() called on an already started object.");

  self->m_was_started   = true;
  self->m_start_pending = true;
  self->m_stack_thread  = stack->thread();

  stack->thread()->callback(self->m_callback_id, [stack, curl_get]() {
      stack->start_get(curl_get);
    });
}

void
CurlGet::close(const std::shared_ptr<CurlGet>& curl_get, system::Thread* callback_thread, bool wait) {
  curl_get->close_self(curl_get, callback_thread, wait);
}

void
CurlGet::close_self(const std::shared_ptr<CurlGet>& curl_get, system::Thread* callback_thread, bool wait) {
  std::unique_lock<std::mutex> guard(m_mutex);

  if (!m_was_started)
    throw torrent::internal_error("CurlGet::close_self() called on an object that was not started.");

  if (m_was_closed)
    throw torrent::internal_error("CurlGet::close_self() called on an already closing object.");

  m_stack_thread->cancel_callback(m_callback_id);

  if (callback_thread != nullptr)
    callback_thread->cancel_callback(m_callback_id);

  if (m_stack == nullptr) {
    if (m_was_started) {
      m_stack_thread     = nullptr;
      m_start_pending    = false;
      m_was_started      = false;
      m_was_closed       = false;
      m_prepare_canceled = false;
      m_retrying_resolve = false;
    }

    return;
  }

  assert(std::this_thread::get_id() != m_stack->thread()->thread_id());
  assert(callback_thread != m_stack->thread());

  m_was_closed = true;

  m_stack->thread()->callback_interrupt(m_callback_id, [curl_stack = m_stack, curl_get]() {
      curl_stack->close_get(curl_get);
    });

  if (wait && m_handle == nullptr)
    m_cond_closed.wait(guard, [this] { return m_handle == nullptr; });
}

bool
CurlGet::prepare_start_unsafe(CurlStack* stack) {
  if (m_handle != nullptr)
    throw torrent::internal_error("CurlGet::prepare_start(...) called on a stacked object.");

  if (!m_start_pending)
    return false;

  m_start_pending = false;

  if (!m_receiver)
    throw torrent::internal_error("CurlGet::prepare_start(...) called with a null stream.");

  if (!m_was_started)
    throw torrent::internal_error("CurlGet::prepare_start(...) called on an object that was not started.");

  if (m_was_closed || m_was_cleaned_up) {
    m_prepare_canceled = true;
    return false;
  }

  m_handle           = curl_easy_init();
  m_stack            = stack;
  m_retrying_resolve = false;

  if (m_handle == nullptr)
    throw torrent::internal_error("Call to curl_easy_init() failed.");

  lt_easy_setopt(m_handle, CURLOPT_URL,           m_url.c_str());
  lt_easy_setopt(m_handle, CURLOPT_WRITEFUNCTION, &CurlGet::receive_write);
  lt_easy_setopt(m_handle, CURLOPT_WRITEDATA,     this);

  // Close function and data must be set before libcurl's create_conn() is called.
  //
  // TODO: Consier all libcurl sockets to be !m_properly_opened for now.
  lt_easy_setopt(m_handle, CURLOPT_OPENSOCKETFUNCTION,  &CurlSocket::open_socket);
  lt_easy_setopt(m_handle, CURLOPT_CLOSESOCKETFUNCTION, &CurlSocket::close_socket);
  lt_easy_setopt(m_handle, CURLOPT_OPENSOCKETDATA,      stack);
  lt_easy_setopt(m_handle, CURLOPT_CLOSESOCKETDATA,     stack);

  // Disable connection reuse as libcurl doesn't provide proper API to handle idle connections being
  // closed/reused.
  //
  // TODO: Remove this when libcurl issues are resolved.
  // TODO: Make sure shutdown quickly cleans up idle connections.

  lt_easy_setopt(m_handle, CURLOPT_FORBID_REUSE, 1l);

  if (!m_range.empty()) {
    // A paused transfer must not share its connection, and thus its socket, with other transfers.
    lt_easy_setopt(m_handle, CURLOPT_HTTP_VERSION,    static_cast<long>(CURL_HTTP_VERSION_1_1));
    lt_easy_setopt(m_handle, CURLOPT_RANGE,           m_range.c_str());
    lt_easy_setopt(m_handle, CURLOPT_CONNECTTIMEOUT,  60l);
    lt_easy_setopt(m_handle, CURLOPT_LOW_SPEED_LIMIT, 1l);
    lt_easy_setopt(m_handle, CURLOPT_LOW_SPEED_TIME,  static_cast<long>(m_timeout));

  } else if (m_timeout != 0) {
    lt_easy_setopt(m_handle, CURLOPT_CONNECTTIMEOUT, 60l);
    lt_easy_setopt(m_handle, CURLOPT_TIMEOUT,        static_cast<long>(m_timeout));
  }

  if (m_max_file_size != 0)
    lt_easy_setopt(m_handle, CURLOPT_MAXFILESIZE, static_cast<long>(m_max_file_size));

  if (m_redirect_only_http_https) {
#if CURL_AT_LEAST_VERSION(7, 85, 0)
    lt_easy_setopt(m_handle, CURLOPT_REDIR_PROTOCOLS_STR, "http,https");
#else
    lt_easy_setopt(m_handle, CURLOPT_REDIR_PROTOCOLS,     CURLPROTO_HTTP | CURLPROTO_HTTPS);
#endif
  }

  lt_easy_setopt(m_handle, CURLOPT_NOSIGNAL,       1l);
  lt_easy_setopt(m_handle, CURLOPT_FOLLOWLOCATION, 1l);
  lt_easy_setopt(m_handle, CURLOPT_MAXREDIRS,      5l);

  if (m_range.empty())
    lt_easy_setopt(m_handle, CURLOPT_ENCODING, "");

  // Note that if the url has a numeric IP address, libcurl will not respect the CURLOPT_IPRESOLVE
  // option.
  //
  // We need to make CurlGet fail on numeric urls which do not match the resolve type.

  if (m_initial_resolve == RESOLVE_NONE)
    throw torrent::internal_error("CurlGet::prepare_start_unsafe() called with m_initial_resolve set to RESOLVE_NONE.");

  if (m_initial_resolve == RESOLVE_WHATEVER) {
    lt_easy_setopt(m_handle, CURLOPT_IPRESOLVE, CURL_IPRESOLVE_WHATEVER);
    return true;
  }

  try {
    try {
      if (prepare_resolve_unsafe(m_initial_resolve))
        return true;

    } catch (const torrent::input_error& e) {
      if (m_retry_resolve == RESOLVE_NONE)
        throw;

      // TODO: Save the error msg for later.
    }

    m_retrying_resolve = true;

    if (prepare_resolve_unsafe(m_retry_resolve))
      return true;

    throw torrent::input_error("Exhausted all resolve options.");

  } catch (const torrent::input_error& e) {
    m_prepare_canceled = true;
    utils::slot_list_call(m_signal_failed, e.what());
    return false;
  }
}

void
CurlGet::activate_unsafe() {
  if (m_active)
    throw torrent::internal_error("CurlGet::activate() called on an already active handle.");

  CURLMcode code = curl_multi_add_handle(m_stack->handle(), m_handle);

  if (code != CURLM_OK)
    throw torrent::internal_error("CurlGet::activate() error calling curl_multi_add_handle: " + std::string(curl_multi_strerror(code)));

  m_active = true;
}

void
CurlGet::deactivate_unsafe() {
  if (!m_active)
    throw torrent::internal_error("CurlGet::deactivate() called on an inactive handle.");

  CURLMcode code = curl_multi_remove_handle(m_stack->handle(), m_handle);

  if (code != CURLM_OK)
    throw torrent::internal_error("CurlGet::deactivate() error calling curl_multi_remove_handle: " + std::string(curl_multi_strerror(code)));

  m_active = false;
}

void
CurlGet::cleanup_unsafe() {
  if (m_handle != nullptr) {
    if (m_active)
      deactivate_unsafe();

    curl_easy_cleanup(m_handle);

    m_handle = nullptr;
    m_stack  = nullptr;

  } else {
    if (!m_prepare_canceled)
      throw torrent::internal_error("CurlGet::cleanup() called on an object that has no m_handle yet m_prepare_canceled is false.");
  }

  m_stack_thread     = nullptr;
  m_start_pending    = false;
  m_was_started      = false;
  m_was_closed       = false;
  m_prepare_canceled = false;
  m_retrying_resolve = false;

  // Use a separate cleanup flag so the state handling when retrying different resolves still works
  // properly.
  //
  // TODO: Review if this causes any issues.
  m_was_cleaned_up   = true;
}

// Slots can be added at any time, however once trigger_* is called, it will make a copy of the
// current list.
void
CurlGet::add_done_slot(const std::function<void()>& slot) {
  auto guard = lock_guard();

  if (m_was_started)
    throw torrent::internal_error("CurlGet::add_done_slot() called on a started object.");

  m_signal_done.push_back(slot);
}

void
CurlGet::add_failed_slot(const std::function<void(const std::string&)>& slot) {
  auto guard = lock_guard();

  if (m_was_started)
    throw torrent::internal_error("CurlGet::add_failed_slot() called on a started object.");

  m_signal_failed.push_back(slot);
}

bool
CurlGet::retry_resolve() {
  auto guard = lock_guard();

  if (m_handle == nullptr)
    throw torrent::internal_error("CurlGet::retry_ipv6() called on a null m_handle.");

  if (m_retrying_resolve || m_retry_resolve == RESOLVE_NONE)
    return false;

  deactivate_unsafe();

  m_retrying_resolve = true;

  try {
    if (!prepare_resolve_unsafe(m_retry_resolve))
      return false;

    activate_unsafe();
    return true;

  } catch (const torrent::input_error& e) {
    // TODO: Consider adding to error message.
    return false;
  }
}

void
CurlGet::trigger_done() {
  // An answer without a body never reached receive_write().
  if (!verify_status())
    return trigger_failed("");

  auto guard = lock_guard();

  // Not really needed, but just in case.
  m_retrying_resolve = true;

  if (m_was_closed)
    return;

  LT_LOG("signal done : size:%" PRIi64 " slots:%zu", size_download_unsafe(), m_signal_done.size());

  utils::slot_list_call(m_signal_done);
}

void
CurlGet::trigger_failed(const std::string& message) {
  auto guard = lock_guard();

  m_retrying_resolve = true;

  if (m_was_closed)
    return;

  auto reason = [&]() {
      if (m_failed_status == 0)
        return message;

      return "HTTP status " + std::to_string(m_failed_status);
    }();

  LT_LOG("signal failed : %s", reason.c_str());

  // If this is changed, verify RESOLVE_NONE handling is correct.
  utils::slot_list_call(m_signal_failed, reason);
}

void
CurlGet::trigger_cleared_request() {
  auto guard = lock_guard();

  m_retrying_resolve = true;

  if (m_was_closed)
    return;

  if (m_active)
    deactivate_unsafe();

  LT_LOG("signal force cleared", 0);

  utils::slot_list_call(m_signal_failed, "Request force cleared.");
}

bool
CurlGet::verify_status() {
  auto guard = lock_guard();

  if (m_range.empty() || m_status_verified)
    return true;

  long status{};
  curl_easy_getinfo(m_handle, CURLINFO_RESPONSE_CODE, &status);

  if (status != 206) {
    m_failed_status = status;
    return false;
  }

  m_status_verified = true;
  return true;
}

void
CurlGet::resume(const std::shared_ptr<CurlGet>& curl_get) {
  auto guard = curl_get->lock_guard();

  if (!curl_get->m_was_started || curl_get->m_was_closed)
    return;

  curl_get->m_stack_thread->callback(curl_get->m_callback_id, [curl_get]() {
      curl_get->resume_self();
    });
}

void
CurlGet::resume_self() {
  {
    auto guard = lock_guard();

    if (!m_active || m_was_closed)
      return;
  }

  // The lock isn't held as this can call receive_write(), and only this thread clears the handle.
  auto code = curl_easy_pause(m_handle, CURLPAUSE_CONT);

  if (code != CURLE_OK)
    trigger_failed(curl_easy_strerror(code));
}

size_t
CurlGet::receive_write(const char* data, size_t size, size_t nmemb, CurlGet* handle) {
  if (!handle->verify_status())
    return 0;

  switch (handle->m_receiver(data, size * nmemb)) {
  case HttpGet::receive_result::accepted:
    return size * nmemb;

  case HttpGet::receive_result::paused:
    CurlSocket::set_paused(handle->m_handle, handle->m_stack);
    return CURL_WRITEFUNC_PAUSE;

  default:
    return 0;
  }
}

bool
CurlGet::prepare_resolve_unsafe(resolve_type current_resolve) {
  auto [inet_address, inet_device, inet6_address, inet6_device] = runtime::network_config()->bind_tcp_addresses_or_null();

  int detected_family = utils::uri_detect_numeric(m_url);

  auto set_interface_fn = [this](auto& address, auto& device) {
      if (address->sa_family != AF_UNSPEC && !device.empty()) {
        lt_easy_setopt(m_handle, CURLOPT_INTERFACE, ("ifhost!" + device + "!" + sa_addr_str(address.get())).c_str());
      } else if (address->sa_family != AF_UNSPEC) {
        lt_easy_setopt(m_handle, CURLOPT_INTERFACE, ("host!" + sa_addr_str(address.get())).c_str());
      } else if (!device.empty()) {
        lt_easy_setopt(m_handle, CURLOPT_INTERFACE, ("if!" + device).c_str());
      }
    };

  switch (current_resolve) {
  case RESOLVE_IPV4:
    if (inet_address == nullptr)
      throw torrent::input_error("Bind address for requested IP protocol(s) not available.");

    if (detected_family == AF_INET6)
      throw torrent::input_error("Numeric IPv6 address in url, but IPv4 was requested.");

    set_interface_fn(inet_address, inet_device);

    lt_easy_setopt(m_handle, CURLOPT_IPRESOLVE, CURL_IPRESOLVE_V4);
    return true;

  case RESOLVE_IPV6:
    if (inet6_address == nullptr)
      throw torrent::input_error("Bind address for requested IP protocol(s) not available.");

    if (detected_family == AF_INET)
      throw torrent::input_error("Numeric IPv4 address in url, but IPv6 was requested.");

    set_interface_fn(inet6_address, inet6_device);

    lt_easy_setopt(m_handle, CURLOPT_IPRESOLVE, CURL_IPRESOLVE_V6);
    return true;

  case RESOLVE_NONE:
    return false;

  default:
    throw torrent::internal_error("CurlGet::prepare_resolve_unsafe() reached unreachable code with invalid current_resolve.");
  }
}

} // namespace torrent::net

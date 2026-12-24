#ifndef LIBTORRENT_NET_CURL_GET_H
#define LIBTORRENT_NET_CURL_GET_H

#include <condition_variable>
#include <functional>
#include <iosfwd>
#include <list>
#include <memory>
#include <mutex>
#include <string>
#include <curl/curl.h>

#include "torrent/net/http_get.h"
#include "torrent/system/thread.h"

namespace torrent::net {

class CurlStack;

class CurlGet {
public:
  enum resolve_type {
    RESOLVE_NONE,
    RESOLVE_WHATEVER,
    RESOLVE_IPV4,
    RESOLVE_IPV6
  };

  using receiver_type = std::function<HttpGet::receive_result(const char*, size_t)>;

  CurlGet(std::string url = "", std::shared_ptr<std::ostream> stream = nullptr);
  ~CurlGet();

  static void         start(const std::shared_ptr<CurlGet>& curl_get, CurlStack* stack);
  static void         close(const std::shared_ptr<CurlGet>& curl_get, system::Thread* thread, bool wait);

  static void         close_and_keep_callbacks(const std::shared_ptr<CurlGet>& curl_get);
  static void         close_and_cancel_callbacks(const std::shared_ptr<CurlGet>& curl_get, system::Thread* callback_thread);
  static void         close_and_wait(const std::shared_ptr<CurlGet>& curl_get);

  // Continues a transfer the receiver paused.
  static void         resume(const std::shared_ptr<CurlGet>& curl_get);

  bool                is_stacked() const;
  bool                is_active() const;
  bool                is_closing() const;

  auto&               callback_id();
  CurlStack*          curl_stack() const;

  const std::string&  url() const;

  int64_t             size_done();
  int64_t             size_total();

  void                reset(const std::string& url, std::shared_ptr<std::ostream> str);

  void                wait_for_close();
  bool                try_wait_for_close();

  uint32_t            timeout() const;
  void                set_timeout(uint32_t seconds);

  uint32_t            max_file_size() const;
  void                set_max_file_size(uint32_t bytes);

  void                set_initial_resolve(resolve_type type);
  void                set_retry_resolve(resolve_type type);

  void                set_redirect_only_http_https();

  // Asks for the bytes first to last, uncompressed. An answer other than 206 fails the request, and
  // timeout() is how long the server may send nothing rather than how long the request may take.
  void                set_range(uint64_t first, uint64_t last);

  // Gets the data in place of the stream, called by the stack's thread. A paused receiver gets the
  // same data again after resume().
  void                set_receiver(receiver_type&& receiver);

  // The status that failed the request, or 0.
  long                failed_status() const;

  // The owner of the Http object must close it as soon as possible after receiving the signal, as
  // the implementation may allocate limited resources during its lifetime.
  //
  // These slots should not directly modify the CurlGet or CurlStack, and instead use callbacks,
  // etc, for such actions.
  //
  // The slots should be non-blocking and the CurlGet object will remain locked during the call, and
  // as such cannot be modified.
  //
  // The slots won't be called after set_was_closed() is called.

  void                add_done_slot(const std::function<void()>& slot);
  void                add_failed_slot(const std::function<void(const std::string&)>& slot);

  // TODO: Add add_deleted_slot, or a list of threads to remove callbacks from?

protected:
  friend class CurlStack;

  void                close_self(const std::shared_ptr<CurlGet>& curl_get, system::Thread* thread, bool wait);

  // We need to lock when changing any of the values publically accessible. This means we don't need
  // to lock when changing the underlying vector.
  void                lock() const                    { m_mutex.lock(); }
  auto                lock_guard() const              { return std::lock_guard(m_mutex); }
  void                unlock() const                  { m_mutex.unlock(); }
  auto&               mutex() const                   { return m_mutex; }

  bool                is_active_unsafe() const           { return m_active; }
  bool                is_prepare_canceled_unsafe() const { return m_prepare_canceled; }
  bool                is_closing_unsafe() const          { return m_was_closed; }

  int64_t             size_download_unsafe();

  auto                handle_unsafe() const           { return m_handle; }

  [[nodiscard]] bool  prepare_start_unsafe(CurlStack* stack);

  void                activate_unsafe();
  void                deactivate_unsafe();
  void                cleanup_unsafe();

  bool                retry_resolve();

  void                notify_closed()                 { m_cond_closed.notify_all(); }

  void                trigger_done();
  void                trigger_failed(const std::string& message);
  void                trigger_cleared_request();

private:
  CurlGet(const CurlGet&) = delete;
  CurlGet& operator=(const CurlGet&) = delete;

  static size_t       receive_write(const char* data, size_t size, size_t nmemb, CurlGet* handle);

  bool                prepare_resolve_unsafe(resolve_type current_resolve);

  bool                verify_status();
  void                resume_self();

  system::callback_id m_callback_id;

  mutable std::mutex  m_mutex;

  CURL*               m_handle{};
  CurlStack*          m_stack{};
  system::Thread*     m_stack_thread{};

  bool                m_active{};
  bool                m_prepare_canceled{};
  bool                m_start_pending{};
  bool                m_was_started{};
  bool                m_was_closed{};
  bool                m_was_cleaned_up{};

  resolve_type        m_initial_resolve{RESOLVE_WHATEVER};
  resolve_type        m_retry_resolve{RESOLVE_NONE};
  bool                m_retrying_resolve{};

  // When you change timeout to a different type, update curl_get.cc where it multiplies
  // 1s*m_timeout.

  std::string                   m_url;
  std::shared_ptr<std::ostream> m_stream;
  receiver_type                 m_receiver;

  std::string                   m_range;
  bool                          m_status_verified{};
  long                          m_failed_status{};

  uint32_t                      m_timeout{60};
  uint32_t                      m_max_file_size{};
  bool                          m_redirect_only_http_https{};

  std::condition_variable       m_cond_closed;

  std::list<std::function<void()>>                   m_signal_done;
  std::list<std::function<void(const std::string&)>> m_signal_failed;
};

inline void
CurlGet::close_and_keep_callbacks(const std::shared_ptr<CurlGet>& curl_get) {
  close(curl_get, nullptr, false);
}

inline void
CurlGet::close_and_cancel_callbacks(const std::shared_ptr<CurlGet>& curl_get, system::Thread* thread) {
  close(curl_get, thread, false);
}

inline void
CurlGet::close_and_wait(const std::shared_ptr<CurlGet>& curl_get) {
  close(curl_get, nullptr, true);
}

inline bool               CurlGet::is_stacked() const  { auto guard = lock_guard(); return m_handle != nullptr; }
inline bool               CurlGet::is_active() const   { auto guard = lock_guard(); return m_active; }
inline bool               CurlGet::is_closing() const  { auto guard = lock_guard(); return m_was_closed; }
inline auto&              CurlGet::callback_id()       { return m_callback_id; }
inline CurlStack*         CurlGet::curl_stack() const  { auto guard = lock_guard(); return m_stack; }
inline const std::string& CurlGet::url() const         { auto guard = lock_guard(); return m_url; }
inline uint32_t           CurlGet::timeout() const     { auto guard = lock_guard(); return m_timeout; }
inline uint32_t           CurlGet::max_file_size() const { auto guard = lock_guard(); return m_max_file_size; }
inline long               CurlGet::failed_status() const { auto guard = lock_guard(); return m_failed_status; }

} // namespace torrent::net

#endif // LIBTORRENT_NET_CURL_GET_H

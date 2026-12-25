#ifndef LIBTORRENT_NET_CURL_SOCKET_H
#define LIBTORRENT_NET_CURL_SOCKET_H

#include <curl/curl.h>

#include "net/curl_stack.h"
#include "torrent/system/event.h"

namespace torrent::net {

class CurlGet;

class CurlSocket : public system::Event {
public:
  CurlSocket(CurlStack* stack);
  ~CurlSocket() override;

  const char*         type_name() const override { return "curl_socket"; }

  void                event_read() override;
  void                event_write() override;
  void                event_error() override;

protected:
  friend class CurlGet;
  friend class CurlStack;

  static curl_socket_t open_socket(CurlStack *stack, curlsocktype purpose, struct curl_sockaddr *address);
  static int           close_socket(CurlStack* stack, curl_socket_t fd);

  static int           receive_socket(CURL* easy_handle, curl_socket_t fd, int what, CurlStack* stack, CurlSocket* socket);

  // Lets the next registration of the socket be the resume of 'easy_handle'.
  static void          set_paused(CURL* easy_handle, CurlStack* stack);

private:
  CurlSocket(const CurlSocket&) = delete;
  CurlSocket& operator=(const CurlSocket&) = delete;

  static CurlSocket*  handle_poll_new(CURL* easy_handle, curl_socket_t fd, CurlStack* stack);
  static int          handle_poll_remove(CURL* easy_handle, curl_socket_t fd, CurlStack* stack, CurlSocket* socket);

  void                handle_action(int ev_bitmask);
  static void         handle_action_simple(CurlStack* stack, int fd, int ev_bitmask);

  void                clear_and_erase_self(CurlStack::socket_map_type::iterator itr);

  CurlStack*          m_stack{};
  CURL*               m_easy_handle{};

  bool                m_curl_internal{};
  bool                m_curl_zombie{};
  bool                m_paused{};

  std::weak_ptr<CurlSocket> m_self_ptr{};
};

} // namespace torrent::net

#endif

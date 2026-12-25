#ifndef LIBTORRENT_NET_EVENT_FD_H
#define LIBTORRENT_NET_EVENT_FD_H

#include <atomic>

#include "torrent/system/event.h"

namespace torrent::net {

// Uses a pipe where eventfd is not available.
class EventFd : public system::Event {
public:
  EventFd() = default;
  ~EventFd() override;

  const char*         type_name() const override { return "eventfd"; }

  void                add_to_poll();
  void                remove_from_poll(system::Poll* poll);

  void                send_signal();

protected:
  void                event_read() override;
  void                event_write() override;
  void                event_error() override;

private:
  align_cacheline

  std::atomic<int>    m_safe_fd{-1};

#ifndef USE_EPOLL
  int                 m_write_fd{-1};
#endif
};

} // namespace torrent::net

#endif

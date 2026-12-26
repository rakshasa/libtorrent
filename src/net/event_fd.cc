#include "config.h"

#include "net/event_fd.h"

#include <unistd.h>

#ifdef USE_EPOLL
#include <sys/eventfd.h>
#endif

#include "torrent/exceptions.h"
#include "torrent/net/fd.h"
#include "torrent/runtime/socket_manager.h"
#include "torrent/system/poll.h"

namespace torrent::net {

// Not closed on removal, where a late send_signal() could write to a reused descriptor.
EventFd::~EventFd() {
  // Can be 0-2 if stdio was closed, which fd_close() refuses.
  if (is_open())
    ::close(file_descriptor());

#ifndef USE_EPOLL
  if (m_write_fd != -1)
    ::close(m_write_fd);
#endif
}

void
EventFd::add_to_poll() {
  errno = 0;

#ifdef USE_EPOLL
  set_file_descriptor(::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC));

  if (file_descriptor() == -1)
    throw internal_error("EventFd::add_to_poll() eventfd failed: " + std::string(std::strerror(errno)));

  m_safe_fd = file_descriptor();
#else
  int read_fd{-1};

  fd_open_pipe(read_fd, m_write_fd);
  set_file_descriptor(read_fd);

  if (!fd_set_nonblock(read_fd) || !fd_set_nonblock(m_write_fd))
    throw internal_error("EventFd::add_to_poll() setting pipe non-blocking failed: " + std::string(std::strerror(errno)));

  m_safe_fd = m_write_fd;
#endif

  runtime::socket_manager()->register_event_or_throw(this, runtime::category_internal, [this]() {
      this_thread::poll()->open(this);
      this_thread::poll()->insert_read(this);
    });
}

void
EventFd::remove_from_poll(system::Poll* poll) {
  if (!is_open())
    return;

  m_safe_fd = -1;

  runtime::socket_manager()->unregister_event_or_throw(this, [this, poll]() {
      poll->remove_and_close(this);
    });
}

// Poll uses a state flag to ensure we only send a signal once per interrupt.
void
EventFd::send_signal() {
  uint64_t value = 1;

  while (true) {
    switch (::write(m_safe_fd.load(), &value, sizeof(value))) {
    case sizeof(value):
      return;

    case 0:
      throw internal_error("EventFd::send_signal() write returned 0: " + this_thread::thread_name_str());

    case -1:
      if (errno == EINTR)
        continue;

      // Only happens if the eventfd counter is at its maximum value or the pipe is full, so it's
      // already interrupting.
      if (errno == EAGAIN || errno == EWOULDBLOCK)
        return;

      // Ignore spurious interrupt attempts right before/after threads enter their event loop.
      if (errno == EBADF && m_safe_fd == -1)
        return;

      throw internal_error("EventFd::send_signal() write failed: " + this_thread::thread_name_str() + " : " + std::string(std::strerror(errno)));

    default:
      throw internal_error("EventFd::send_signal() write returned unexpected value: " + this_thread::thread_name_str());
    }
  }
}

void
EventFd::event_read() {
  uint64_t value;

  while (true) {
    switch (::read(file_descriptor(), &value, sizeof(value))) {
    case sizeof(value):
      return;

    case 0:
      throw internal_error("EventFd::event_read() read returned 0: " + this_thread::thread_name_str());

    case -1:
      if (errno == EINTR)
        continue;

      if (errno == EAGAIN || errno == EWOULDBLOCK)
        return;

      throw internal_error("EventFd::event_read() read failed: " + std::string(std::strerror(errno)));

    default:
      throw internal_error("EventFd::event_read() read returned unexpected value: " + this_thread::thread_name_str());
    }
  }
}

void
EventFd::event_write() {
  throw internal_error("EventFd::event_write() called but EventFd does not support writing.");
}

void
EventFd::event_error() {
  throw internal_error("EventFd::event_error() called but EventFd does not support error events.");
}

} // namespace torrent::net

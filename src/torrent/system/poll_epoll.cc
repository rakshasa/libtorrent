#include "config.h"

#ifdef USE_EPOLL

#include "torrent/system/poll.h"

#include <cassert>
#include <climits>
#include <fstream>
#include <unistd.h>
#include <sys/epoll.h>

#include "net/event_fd.h"
#include "torrent/exceptions.h"
#include "torrent/ext/chrono.h"
#include "torrent/net/fd.h"
#include "torrent/system/event.h"
#include "torrent/system/thread.h"
#include "torrent/system/types.h"
#include "torrent/utils/log.h"

#define LT_LOG(log_fmt, ...)                                        \
  lt_log_print(LOG_SYSTEM_POLL, "epoll: " log_fmt, __VA_ARGS__);

#define LT_LOG_EVENT(log_fmt, ...)                                      \
  lt_log_print(LOG_SYSTEM_POLL, "epoll->%i : %s : " log_fmt, event->file_descriptor(), event->type_name(), __VA_ARGS__);

#ifdef DEBUG

#define LT_LOG_DEBUG_DATA_FD(log_fmt, ...)                                \
  lt_log_print(LOG_SYSTEM_POLL, "epoll->%i: " log_fmt, itr->data.fd, __VA_ARGS__);

#else
#define LT_LOG_DEBUG_DATA_FD(log_fmt, ...)
#endif

namespace torrent::system {

class PollEvent {
public:
  PollEvent(system::Event* event) : event(event) {}
  ~PollEvent() = default;

  uint32_t            mask{};
  system::Event*      event{};
};

class PollInternal {
public:
  using Table = std::map<unsigned int, std::shared_ptr<PollEvent>>;

  uint32_t            event_mask(system::Event* event);
  void                set_event_mask(system::Event* event, uint32_t mask);

  void                flush();
  void                modify(system::Event* event, unsigned short op, uint32_t mask, uint32_t old_mask);

  int                 m_fd{};

  unsigned int        m_max_sockets{};
  unsigned int        m_max_events{};
  unsigned int        m_waiting_events{};

  unsigned int        m_callback_interrupt_backoff{};

  Table                                 m_table;
  std::unique_ptr<struct epoll_event[]> m_events;

  net::EventFd        m_wake_event;
};

uint32_t
PollInternal::event_mask(system::Event* event) {
  if (event->file_descriptor() == -1)
    throw internal_error("PollInternal::event_mask() invalid file descriptor for event: " + event->print_name_fd_str());

  auto itr = m_table.find(event->file_descriptor());

  if (itr == m_table.end())
    throw internal_error("PollInternal::event_mask() event not found: " + event->print_name_fd_str());

  if (event != itr->second->event)
    throw internal_error("PollInternal::event_mask() event mismatch: " + event->print_name_fd_str());

  return itr->second->mask;
}

void
PollInternal::set_event_mask(system::Event* event, uint32_t mask) {
  if (event->file_descriptor() == -1)
    throw internal_error("PollInternal::set_event_mask() invalid file descriptor for event: " + event->print_name_fd_str());

  event->m_poll_event->mask = mask;
}

// See https://github.com/enki/libev/blob/master/ev_epoll.c for suggestions.

void
PollInternal::modify(system::Event* event, unsigned short op, uint32_t mask, uint32_t old_mask) {
  if (event_mask(event) == mask)
    return;

  LT_LOG_EVENT("modify event : op:%hx mask:%hx", op, mask);

  if (event->m_poll_event == nullptr)
    throw internal_error("PollInternal::modify(): event has no PollEvent associated: " + event->print_name_fd_str());

  epoll_event e{};
  e.data.ptr = event->m_poll_event.get();
  e.events = mask;

  set_event_mask(event, mask);

  if (epoll_ctl(m_fd, op, event->file_descriptor(), &e) == -1) {
    switch (op) {
    case EPOLL_CTL_ADD:
      LT_LOG_EVENT("modify event EPOLL_CTL_ADD failed: %s", std::strerror(errno));
      throw internal_error("PollInternal::modify(): epoll_ctl(ADD) error for event: " + event->print_name_fd_str() + " : " + std::string(std::strerror(errno)));

    case EPOLL_CTL_MOD:
      if (errno == ENOENT) {
        LT_LOG_EVENT("modify event EPOLL_CTL_MOD failed with ENOENT", 0);
        // TODO: We might be getting removed because EPOLLERR is not considered being in the poll?
        //
        // We still seem to be getting error events (verify with libcurl idle poll).
        //
        // Add a test here to see if we're moving from no events to some events, and only retry in that case.

        if (old_mask & (EPOLLIN | EPOLLOUT)) {
          LT_LOG_EVENT("modify event EPOLL_CTL_MOD cannot retry as old mask had read/write", 0);
          throw internal_error("PollInternal::modify(): epoll_ctl(MOD) error for event: " + event->print_name_fd_str() + " : in read/write but got ENOENT");
        }

        if (epoll_ctl(m_fd, EPOLL_CTL_ADD, event->file_descriptor(), &e) == 0) {
          LT_LOG_EVENT("modify event EPOLL_CTL_ADD retry after ENOENT succeeded", 0);
          return;
        }
      }

      LT_LOG_EVENT("modify event EPOLL_CTL_MOD failed: %s", std::strerror(errno));
      throw internal_error("PollInternal::modify(): epoll_ctl(MOD) error for event: " + event->print_name_fd_str() + " : " + std::string(std::strerror(errno)));

    case EPOLL_CTL_DEL:
      LT_LOG_EVENT("modify event EPOLL_CTL_DEL failed: %s", std::strerror(errno));
      throw internal_error("PollInternal::modify(): epoll_ctl(DEL) error for event: " + event->print_name_fd_str() + " : " + std::string(std::strerror(errno)));

    default:
      throw internal_error("PollInternal::modify(): unknown epoll_ctl operation: " + std::to_string(op) + " for event: " + event->print_name_fd_str());
    }
  }
}

//
// Poll:
//

std::unique_ptr<Poll>
Poll::create() {
  auto socket_open_max = []() {
      auto sysconf_result = ::sysconf(_SC_OPEN_MAX);
      auto sysconf_errno  = errno;

      if (sysconf_result != -1 && sysconf_result < INT_MAX / 2)
        return static_cast<unsigned int>(sysconf_result);

      std::ifstream file("/proc/sys/fs/file-max");
      unsigned long global_max;

      file >> global_max;

      if (file.fail()) {
        auto msg = "Poll::create() : sysconf(_SC_OPEN_MAX) and /proc/sys/fs/file-max failed : " +
          system::errno_enum_str(sysconf_errno) + " : " + system::errno_enum_str(errno);

        LT_LOG("%s", msg.c_str());
        throw internal_error(msg);
      }

      return std::min<unsigned int>(global_max, 16384u);
    }();

  int fd = fd_open_epoll(socket_open_max);

  if (fd == -1)
    throw internal_error("Poll::create() : epoll_create() failed : " + std::string(std::strerror(errno)));

  auto poll = new Poll();

  poll->m_internal                = std::make_unique<PollInternal>();
  poll->m_internal->m_fd          = fd;
  poll->m_internal->m_max_sockets = static_cast<unsigned int>(socket_open_max);
  poll->m_internal->m_max_events  = 1024;
  poll->m_internal->m_events      = std::make_unique<struct epoll_event[]>(poll->m_internal->m_max_events);

  return std::unique_ptr<Poll>(poll);
}

Poll::~Poll() {
  assert(m_internal->m_table.empty() && "Poll::~Poll() called with non-empty event table.");

  ::close(m_internal->m_fd);
  m_internal->m_fd = -1;
}

void
Poll::init_thread() {
  m_internal->m_wake_event.add_to_poll();
}

void
Poll::cleanup_thread() {
  if (m_internal->m_wake_event.is_open())
    m_internal->m_wake_event.remove_from_poll(this);
}

unsigned int
Poll::do_poll(std::chrono::microseconds timeout) {
  int status = poll(timeout);

  this_thread::thread()->set_cached_time(torrent::ext::time_since_epoch());

  if (status == -1) {
    if (errno != EINTR)
      throw internal_error("Poll::work() " + std::string(std::strerror(errno)));

    return 0;
  }

  return process();
}

void
Poll::do_interrupt() {
  int expected_state = flag_polling;

  if (!m_polling_state.compare_exchange_strong(expected_state, flag_polling | flag_interrupted,
                                               std::memory_order_release, std::memory_order_relaxed))
    return;

  m_internal->m_wake_event.send_signal();
}

void
Poll::do_shutdown_interrupt() {
  if (m_polling_state.fetch_or(flag_interrupted, std::memory_order_release) != flag_polling)
    return;

  m_internal->m_wake_event.send_signal();
}

int
Poll::poll(std::chrono::microseconds timeout) {
  auto previous_state = m_polling_state.fetch_or(flag_polling, std::memory_order_acquire);

  bool callback_interrupting{};

  if (previous_state & flag_interrupted || system::Thread::self()->has_any_callbacks()) {
    auto backoff_shift = std::min(m_internal->m_callback_interrupt_backoff, 3u);

    if (backoff_shift > 0)
      timeout = std::min(1000us * (1 << (backoff_shift - 1)), timeout);
    else
      timeout = 0us;

    callback_interrupting = true;
  }

  int nfds = ::epoll_wait(m_internal->m_fd,
                          m_internal->m_events.get(),
                          m_internal->m_max_events,
                          static_cast<int>(timeout.count() / 1000));

  m_polling_state.fetch_and(~flag_state_mask, std::memory_order_release);

  if (nfds == -1)
    return -1;

  if (nfds == 1 && callback_interrupting && m_internal->m_events[0].data.fd == m_internal->m_wake_event.file_descriptor())
    m_internal->m_callback_interrupt_backoff++;
  else
    m_internal->m_callback_interrupt_backoff = 0;

  m_internal->m_waiting_events = nfds;
  return nfds;
}

// We check m_internal->m_table to make sure the Event is still listening to the
// event, so it is safe to remove Event's while in working.
//
// TODO: Do we want to guarantee if the Event has been removed from
// some event but not closed, it won't call that event? Think so...
unsigned int
Poll::process() {
  unsigned int count{};

  m_processing = true;
  m_closed_events.clear();

  for (epoll_event *itr = m_internal->m_events.get(), *last = m_internal->m_events.get() + m_internal->m_waiting_events; itr != last; ++itr) {
    if (system::Thread::self()->has_interrupt_callbacks())
      system::Thread::self()->process_callbacks(true);

    auto* poll_event = static_cast<PollEvent*>(itr->data.ptr);

    if (itr->events & EPOLLERR) {
      count++;

      if (poll_event->event == nullptr)
        continue;

      auto event_info = poll_event->event->print_name_fd_str();

      poll_event->event->event_error();

      if (poll_event->mask != 0)
        throw internal_error("Poll::process() event_error called but event mask not cleared: " + event_info);

      // We assume that the event gets closed if we get an error.
      continue;
    }

    if (itr->events & EPOLLIN && poll_event->mask & EPOLLIN) {
      poll_event->event->event_read();
      count++;
    }

    if (itr->events & EPOLLOUT && poll_event->mask & EPOLLOUT) {
      poll_event->event->event_write();
      count++;
    }
  }

  m_closed_events.clear();
  m_processing = false;

  m_internal->m_waiting_events = 0;

  return count;
}

uint32_t
Poll::open_max() const {
  return m_internal->m_max_sockets;
}

// TODO: Change open() to take initial filter state.
// TODO: Make open register for at least error events.

void
Poll::open(system::Event* event) {
  LT_LOG_EVENT("open event", 0);

  if (event->file_descriptor() == -1)
    throw internal_error("Poll::open() invalid file descriptor for event: " + event->print_name_fd_str());

  if (event->m_poll_event != nullptr)
    throw internal_error("Poll::open() called but the event is already associated with a poll: " + event->print_name_fd_str());

  if (m_internal->m_table.find(event->file_descriptor()) != m_internal->m_table.end())
    throw internal_error("Poll::open() event already exists: " + event->print_name_fd_str());

  event->m_poll_event = std::make_shared<PollEvent>(event);

  m_internal->m_table[event->file_descriptor()] = event->m_poll_event;
}

void
Poll::close(system::Event* event) {
  LT_LOG_EVENT("close event", 0);

  auto* poll_event = event->m_poll_event.get();

  if (poll_event == nullptr)
    return;

  if (poll_event->event != event)
    throw internal_error("Poll::close() event mismatch: " + event->print_name_fd_str());

  if (m_internal->event_mask(event) != 0)
    throw internal_error("Poll::close() called but the file descriptor is active: " + event->print_name_fd_str());

  if (m_internal->m_table.erase(event->file_descriptor()) == 0)
    throw internal_error("Poll::close() event not found: " + event->print_name_fd_str());

  if (m_processing)
    m_closed_events.push_back(event->m_poll_event);

  poll_event->event   = nullptr;
  event->m_poll_event = nullptr;
}

bool
Poll::in_read(system::Event* event) {
  return m_internal->event_mask(event) & EPOLLIN;
}

bool
Poll::in_write(system::Event* event) {
  return m_internal->event_mask(event) & EPOLLOUT;
}

void
Poll::insert_read(system::Event* event) {
  auto mask = m_internal->event_mask(event);

  if (mask & EPOLLIN)
    return;

  LT_LOG_EVENT("insert read", 0);

  m_internal->modify(event,
                     mask ? EPOLL_CTL_MOD : EPOLL_CTL_ADD,
                     mask | EPOLLIN,
                     mask);
}

void
Poll::insert_write(system::Event* event) {
  auto mask = m_internal->event_mask(event);

  if (mask & EPOLLOUT)
    return;

  LT_LOG_EVENT("insert write", 0);

  m_internal->modify(event,
                     mask ? EPOLL_CTL_MOD : EPOLL_CTL_ADD,
                     mask | EPOLLOUT,
                     mask);
}

void
Poll::insert_write_edge(system::Event* event) {
  auto mask = m_internal->event_mask(event);

  if (mask & EPOLLIN)
    throw internal_error("Poll::insert_write_edge() called for an event that reads: " + event->print_name_fd_str());

  if (mask & EPOLLOUT)
    return;

  LT_LOG_EVENT("insert write edge", 0);

  m_internal->modify(event, EPOLL_CTL_ADD, EPOLLOUT | EPOLLET, mask);
}

void
Poll::remove_read(system::Event* event) {
  auto mask     = m_internal->event_mask(event);
  auto new_mask = mask & ~EPOLLIN;

  if (!(mask & EPOLLIN))
    return;

  LT_LOG_EVENT("remove read", 0);

  m_internal->modify(event,
                     new_mask ? EPOLL_CTL_MOD : EPOLL_CTL_DEL,
                     new_mask,
                     mask);
}

void
Poll::remove_write(system::Event* event) {
  auto mask     = m_internal->event_mask(event);
  auto new_mask = mask & ~(EPOLLOUT | EPOLLET);

  if (!(mask & EPOLLOUT))
    return;

  LT_LOG_EVENT("remove write", 0);

  m_internal->modify(event,
                     new_mask ? EPOLL_CTL_MOD : EPOLL_CTL_DEL,
                     new_mask,
                     mask);
}

void
Poll::remove_and_close(system::Event* event) {
  remove_read(event);
  remove_write(event);

  close(event);
}

} // namespace torrent

#endif // USE_EPOLL

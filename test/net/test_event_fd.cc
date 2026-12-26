#include "config.h"

#include "test/net/test_event_fd.h"

#include <fcntl.h>
#include <thread>
#include <unistd.h>

#include "net/event_fd.h"

CPPUNIT_TEST_SUITE_NAMED_REGISTRATION(test_event_fd, "net");

namespace {

class CountingEventFd : public torrent::net::EventFd {
public:
  int                 read_count{};

protected:
  void                event_read() override { EventFd::event_read(); read_count++; }
};

} // namespace

void
test_event_fd::test_signal() {
  CountingEventFd event;
  event.add_to_poll();

  m_main_thread->test_poll_events_without_cached_time();
  CPPUNIT_ASSERT_EQUAL(0, event.read_count);

  std::thread([&event]() {
      event.send_signal();
    }).join();

  m_main_thread->test_poll_events_without_cached_time();
  CPPUNIT_ASSERT_EQUAL(1, event.read_count);

  m_main_thread->test_poll_events_without_cached_time();
  CPPUNIT_ASSERT_EQUAL(1, event.read_count);

  event.remove_from_poll(torrent::this_thread::poll());

  // The poll no longer has it, and a late signal is ignored.
  event.send_signal();
}

void
test_event_fd::test_destroy_closes_descriptor() {
  int fd;

  {
    torrent::net::EventFd event;
    event.add_to_poll();
    fd = event.file_descriptor();

    event.remove_from_poll(torrent::this_thread::poll());
  }

  CPPUNIT_ASSERT(::fcntl(fd, F_GETFD) == -1);
}

void
test_event_fd::test_destroy_closes_standard_descriptor() {
  int saved_stdin = ::dup(STDIN_FILENO);
  ::close(STDIN_FILENO);

  int fd;

  {
    torrent::net::EventFd event;
    event.add_to_poll();
    fd = event.file_descriptor();

    event.remove_from_poll(torrent::this_thread::poll());
  }

  bool closed = ::fcntl(fd, F_GETFD) == -1;

  ::dup2(saved_stdin, STDIN_FILENO);
  ::close(saved_stdin);

  CPPUNIT_ASSERT_EQUAL(STDIN_FILENO, fd);
  CPPUNIT_ASSERT(closed);
}

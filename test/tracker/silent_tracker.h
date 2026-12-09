#ifndef TEST_TRACKER_SILENT_TRACKER_H
#define TEST_TRACKER_SILENT_TRACKER_H

#include <cppunit/TestAssert.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include "torrent/net/socket_address.h"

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

#endif

#include "config.h"

#include "socket_stream.h"

namespace torrent {

char* SocketStream::m_nullBuffer = new char[SocketStream::null_buffer_size];

SocketStream::~SocketStream() = default;

uint32_t
SocketStream::read_stream_throws(void* buf, uint32_t length) {
  int r = read_stream(buf, length);

  if (r == 0)
    throw close_connection();

  if (r < 0) {
    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
      return 0;

    throw_stream_error(errno);
  }

  return r;
}

uint32_t
SocketStream::write_stream_throws(const void* buf, uint32_t length) {
  int r = write_stream(buf, length);

  if (r == 0)
    throw close_connection();

  if (r < 0) {
    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
      return 0;

    throw_stream_error(errno);
  }

  return r;
}

void
SocketStream::throw_stream_error(int error) {
  if (error == 0 || error == ECONNRESET || error == ECONNABORTED)
    throw close_connection();

  if (error == EDEADLK)
    throw blocked_connection();

  throw connection_error(error);
}

} // namespace torrent

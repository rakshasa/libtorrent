#include "config.h"

#include "protocol/web_seed/web_seed.h"

#include "torrent/net/socket_address.h"

namespace torrent::download {

WebSeedBuffer::WebSeedBuffer(size_t max_size, std::function<void()> notify)
  : m_max_size(max_size),
    m_notify(std::move(notify)) {
}

net::HttpGet::receive_result
WebSeedBuffer::receive(const char* data, size_t size) {
  auto guard = std::scoped_lock(m_mutex);

  if (m_notify == nullptr || size > m_max_size)
    return net::HttpGet::receive_result::refused;

  if (size > m_max_size - m_data.size()) {
    m_paused = true;
    return net::HttpGet::receive_result::paused;
  }

  m_data.append(data, size);

  if (!m_notified) {
    m_notified = true;
    m_notify();
  }

  return net::HttpGet::receive_result::accepted;
}

bool
WebSeedBuffer::take(std::string& data, bool& was_paused) {
  auto guard = std::scoped_lock(m_mutex);

  if (m_data.empty()) {
    m_notified = false;
    return false;
  }

  m_data.swap(data);

  was_paused = m_paused;
  m_paused   = false;

  return true;
}

void
WebSeedBuffer::close() {
  auto guard = std::scoped_lock(m_mutex);

  m_notify = nullptr;
}

WebSeed::WebSeed(std::string u)
  : url(std::move(u)),
    peer_info(sa_make_unspec().get()) {
}

} // namespace torrent::download

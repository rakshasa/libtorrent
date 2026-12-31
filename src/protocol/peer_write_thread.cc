#include "config.h"

#include "protocol/peer_write_thread.h"

#include "protocol/peer_writer.h"
#include "torrent/exceptions.h"

namespace torrent {

PeerWriteThread::~PeerWriteThread() = default;

void
PeerWriteThread::init_thread() {
  m_state = STATE_INITIALIZED;
}

void
PeerWriteThread::add_ready(writer_ptr writer) {
  m_ready_writers.push_back(std::move(writer));
}

void
PeerWriteThread::call_events() {
  // Read first, as the callbacks close the sockets of the writers that were removed before it was set.
  bool is_shutting_down = has_do_shutdown();

  process_callbacks();

  // A writer that has more to send adds itself again.
  auto writers = std::move(m_ready_writers);
  m_ready_writers.clear();

  for (auto& writer : writers)
    writer->write_queued();

  if (is_shutting_down) {
    if (has_did_shutdown())
      throw internal_error("Already trigged shutdown.");

    m_flags |= flag_did_shutdown;
    throw shutdown_exception();
  }
}

std::chrono::microseconds
PeerWriteThread::next_timeout() {
  if (!m_ready_writers.empty())
    return 0us;

  return 10s;
}

} // namespace torrent

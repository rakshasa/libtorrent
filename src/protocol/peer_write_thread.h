#ifndef LIBTORRENT_PROTOCOL_PEER_WRITE_THREAD_H
#define LIBTORRENT_PROTOCOL_PEER_WRITE_THREAD_H

#include <memory>
#include <vector>

#include "torrent/system/thread.h"

namespace torrent {

class PeerWriter;

// Sends for the connections that have a PeerWriter. Their sockets are in the poll of this thread for
// writing, and in the one of the main thread for reading.
class PeerWriteThread : public system::Thread {
public:
  using writer_ptr = std::shared_ptr<PeerWriter>;

  ~PeerWriteThread() override;

  const char*         name() const override;

  void                init_thread() override;

  // Used by the main thread, which removes all writers before it stops the thread.
  size_t              writer_count() const;

  void                add_writer();
  void                remove_writer();

  // Called by this thread. Every writer that was added gets one turn each time around.
  void                add_ready(writer_ptr writer);

protected:
  void                      call_events() override;
  std::chrono::microseconds next_timeout() override;

private:
  size_t                  m_writer_count{};

  align_cacheline

  std::vector<writer_ptr> m_ready_writers;
};

inline const char* PeerWriteThread::name() const         { return "rtorrent-send"; }
inline size_t      PeerWriteThread::writer_count() const { return m_writer_count; }
inline void        PeerWriteThread::add_writer()         { m_writer_count++; }
inline void        PeerWriteThread::remove_writer()      { m_writer_count--; }

} // namespace torrent

#endif // LIBTORRENT_PROTOCOL_PEER_WRITE_THREAD_H

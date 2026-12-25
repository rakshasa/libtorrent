#include "config.h"

#include "download/download_core.h"

#include <cassert>

#include "manager.h"
#include "data/chunk_list.h"
#include "data/chunk_write_queue.h"
#include "data/hash_queue.h"
#include "data/hash_checker.h"
#include "data/thread_disk.h"
#include "download/chunk_selector.h"
#include "protocol/handshake_manager.h"
#include "protocol/peer_connection_base.h"
#include "torrent/data/file.h"
#include "torrent/data/file_list.h"
#include "torrent/data/file_manager.h"
#include "torrent/download_info.h"
#include "torrent/exceptions.h"
#include "torrent/peer/connection_list.h"
#include "torrent/peer/peer.h"
#include "torrent/utils/log.h"
#include "tracker/tracker_list.h"
#include "utils/sha1.h"

namespace torrent::download {

DownloadCore::DownloadCore()
  : m_main(std::make_unique<DownloadProtocol>(&m_context)) {
  m_main->tracker_list()->set_info(info());
}

DownloadCore::~DownloadCore() {
  assert(m_cleaned && "DownloadCore destroyed without cleanup.");
}

void
DownloadCore::cleanup() {
  if (info()->is_active())
    m_main->stop();

  if (info()->is_open())
    close();

  DownloadContext::dispatch(m_context.do_cleanup);

  m_cleaned = true;
}

void
DownloadCore::initialize(const std::string& hash, const std::string& id, uint32_t tracker_key) {
  char hashObfuscated[20];
  sha1_salt("req2", 4, hash.c_str(), hash.length(), hashObfuscated);

  info()->mutable_hash().assign(hash.c_str());
  info()->mutable_hash_obfuscated().assign(hashObfuscated);

  info()->mutable_local_id().assign(id.c_str());

  info()->slot_left()      = [this] { return m_main->file_list()->left_bytes(); };
  info()->slot_completed() = [this] { return m_main->file_list()->completed_bytes(); };

  file_list()->mutable_data()->mutable_hash().assign(hash.c_str());

  m_main->tracker_list()->set_key(tracker_key);

  // Waiting writes must be dropped before hash cleanup, which waits for the disk thread.
  m_context.do_close.emplace_back([main = m_main.get()] {
      ThreadDisk::thread_disk()->chunk_write_queue()->remove(main->chunk_list());
    });

  // Hash cleanup must be registered before storage sync and protocol close.
  m_hash_checker = std::make_unique<data::HashChecker>(m_main->chunk_list(), hash_queue(), m_hash, &m_context);

  // Connect various signals and slots.
  m_hash_checker->slot_hash_done()       = [main = m_main.get()](const auto& h, bool matches) { main->receive_chunk_hash_done(h, matches); };
  m_hash_checker->slot_chunk_completed() = [main = m_main.get()](auto index) { main->file_list()->mark_completed(index); };
  m_hash_checker->slot_checked()         = [main = m_main.get(), hash_checker = m_hash_checker.get(), queue = hash_queue()] {
      main->receive_initial_hash(hash_checker, queue);
    };

  m_main->post_initialize();
}

void
DownloadCore::close() {
  DownloadContext::dispatch(m_context.do_close);
  DownloadContext::dispatch(m_context.do_close_final);
}

void
DownloadCore::receive_tick(uint32_t ticks) {
  uintptr_t address = reinterpret_cast<uintptr_t>(this);
  uint32_t offset   = ((address >> 4) ^ (address >> 12) ^ (address >> 20)) % 120;
  DownloadContext::dispatch(m_context.do_tick, ticks + offset);
}

} // namespace torrent::download

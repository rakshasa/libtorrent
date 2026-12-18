#include "config.h"

#include "download/download_core.h"

#include <cassert>

#include "manager.h"
#include "data/chunk_list.h"
#include "data/hash_queue.h"
#include "data/hash_torrent.h"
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
  : m_main(std::make_unique<DownloadMain>(&m_context)) {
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

  m_context.do_hash_check_add = [this](const ChunkHandle& handle) { check_chunk_hash(handle, false); };

  // Hash cleanup must be registered before storage sync and protocol close.
  m_hash_checker = std::make_unique<HashTorrent>(m_main->chunk_list(), hash_queue(), &m_context);

  // Connect various signals and slots.
  m_hash_checker->slot_check_chunk()     = [this](auto h) { check_chunk_hash(h, true); };
  m_hash_checker->delay_checked().slot() = [this]         { receive_initial_hash(); };

  m_main->post_initialize();
}

void
DownloadCore::close() {
  DownloadContext::dispatch(m_context.do_close);
  DownloadContext::dispatch(m_context.do_close_final);
}

void
DownloadCore::receive_initial_hash() {
  if (info()->is_active())
    throw internal_error("DownloadCore::receive_initial_hash() but we're in a bad state.");

  if (!m_hash_checker->is_checking()) {
    m_main->receive_storage_error("Hash checker was unable to map chunk: " + std::string(std::strerror(m_hash_checker->error_number())));

  } else {
    m_hash_checker->confirm_checked();

    if (hash_queue()->has(data()))
      throw internal_error("DownloadCore::receive_initial_hash() found a chunk in the HashQueue.");

    // Initialize the ChunkSelector here so that no chunks will be
    // marked by HashTorrent that are not accounted for.
    m_main->chunk_selector()->initialize(m_main->chunk_statistics());

    m_main->receive_update_priorities();
  }

  if (data()->slot_initial_hash())
    data()->slot_initial_hash()();
}

void
DownloadCore::receive_hash_done(ChunkHandle handle, const char* hash) {
  if (!handle.is_valid())
    throw internal_error("DownloadCore::receive_hash_done(...) called on an invalid chunk.");

  if (!info()->is_open())
    throw internal_error("DownloadCore::receive_hash_done(...) called but the download is not open.");

  if (m_hash_checker->is_checking()) {
    if (hash == NULL) {
      m_hash_checker->receive_chunk_cleared(handle.index());

    } else {
      if (std::memcmp(hash, chunk_hash(handle.index()), 20) == 0)
        m_main->file_list()->mark_completed(handle.index());

      m_hash_checker->receive_chunkdone(handle.index());
    }

    m_main->chunk_list()->release(&handle, ChunkList::release_dont_log);
    return;
  }

  // If hash == NULL we're clearing the queue, so do nothing.
  if (hash != NULL) {
    if (!m_hash_checker->is_checked())
      throw internal_error("DownloadCore::receive_hash_done(...) Was not expecting non-NULL hash.");

    // Receiving chunk hashes after stopping the torrent should be
    // safe.

    if (data()->untouched_bitfield()->get(handle.index()))
      throw internal_error("DownloadCore::receive_hash_done(...) received a chunk that isn't set in ChunkSelector.");

    if (std::memcmp(hash, chunk_hash(handle.index()), 20) == 0) {
      m_main->receive_chunk_hash_succeeded(handle);

    } else {
      // This needs to ensure the chunk is still valid.
      m_main->delegator()->transfer_list()->hash_failed(handle.index(), handle.chunk());
    }
  }

  data()->call_chunk_done(handle.object());
  m_main->chunk_list()->release(&handle, ChunkList::release_default);
}

void
DownloadCore::check_chunk_hash(ChunkHandle handle, bool hashing) {
  // TODO: Hack...
  auto flags = ChunkList::get_blocking;

  if (hashing)
    flags = flags | ChunkList::get_hashing;
  else
    flags = flags | ChunkList::get_not_hashing;

  ChunkHandle new_handle = m_main->chunk_list()->get(handle.index(), flags);
  m_main->chunk_list()->release(&handle, ChunkList::release_default);

  hash_queue()->push_back(new_handle, data(), [this](auto c, auto h) { receive_hash_done(c, h); });
}

void
DownloadCore::receive_tick(uint32_t ticks) {
  uintptr_t address = reinterpret_cast<uintptr_t>(this);
  uint32_t offset   = ((address >> 4) ^ (address >> 12) ^ (address >> 20)) % 120;
  DownloadContext::dispatch(m_context.do_tick, ticks + offset);
}

} // namespace torrent::download

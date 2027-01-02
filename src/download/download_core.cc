#include "config.h"

#include "download/download_core.h"

#include <cassert>
#include <cstring>

#include "manager.h"
#include "data/chunk_list.h"
#include "data/hash_queue.h"
#include "data/hash_checker.h"
#include "download/chunk_selector.h"
#include "download/chunk_statistics.h"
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

void
DownloadCore::set_resume_bitfield(bool all_set) {
  if (hash_checker()->is_checked() || hash_checker()->is_checking())
    throw input_error("set_resume_bitfield: download in invalid state.");

  auto* bitfield = data()->mutable_completed_bitfield();
  bitfield->allocate();

  if (all_set)
    bitfield->set_all();
  else
    bitfield->unset_all();

  data()->update_wanted_chunks();
  hash_checker()->hashing_ranges().clear();
}

void
DownloadCore::set_resume_bitfield(const uint8_t* first, const uint8_t* last) {
  if (hash_checker()->is_checked() || hash_checker()->is_checking())
    throw input_error("set_resume_bitfield: download in invalid state.");

  if (std::distance(first, last) != static_cast<ptrdiff_t>(file_list()->bitfield()->size_bytes()))
    throw input_error("set_resume_bitfield: invalid length.");

  auto* bitfield = data()->mutable_completed_bitfield();
  bitfield->allocate();
  std::memcpy(bitfield->begin(), first, bitfield->size_bytes());
  bitfield->update();

  data()->update_wanted_chunks();
  hash_checker()->hashing_ranges().clear();
}

void
DownloadCore::set_resume_chunks_done(uint32_t chunks_done, uint32_t chunks_wanted) {
  if (info()->is_open() || !data()->mutable_completed_bitfield()->empty())
    throw input_error("set_resume_chunks_done: download in invalid state.");

  chunks_done   = std::min<uint32_t>(chunks_done, file_list()->size_chunks());
  chunks_wanted = std::min<uint32_t>(chunks_wanted, file_list()->size_chunks() - chunks_done);

  data()->mutable_completed_bitfield()->set_size_set(chunks_done);
  data()->set_wanted_chunks(chunks_wanted);
}

void
DownloadCore::update_resume_range(int flags, uint32_t first, uint32_t last) {
  if (hash_checker()->is_checked() || hash_checker()->is_checking())
    throw input_error("update_resume_range: download is hash checked/checking.");

  if (file_list()->bitfield()->empty())
    throw input_error("update_resume_range: bitfield is empty.");

  if (first > last || last > file_list()->bitfield()->size_bits())
    throw input_error("update_resume_range: range is out of bounds.");

  if (flags & resume_range_recheck)
    hash_checker()->hashing_ranges().insert(first, last);

  if (flags & (resume_range_clear | resume_range_recheck)) {
    data()->mutable_completed_bitfield()->unset_range(first, last);
    data()->update_wanted_chunks();
  }
}

DownloadCore::DownloadCore()
  : m_protocol(std::make_unique<DownloadProtocol>(&m_context, data())) {

  m_context.do_is_valid_piece = [this](const Piece& piece) { return m_file_list.is_valid_piece(piece); };

  m_context.do_open_storage = [this](uint32_t flags) {
      m_file_list.open(true, flags & FileList::open_no_create);
      m_chunk_list.resize(m_file_list.size_chunks());
    };
  m_context.do_start_storage = [this](uint32_t flags) {
      // Reopen without hashing advice and create queued zero-length files.
      m_file_list.close_all_files();
      m_file_list.open(false, flags & ~FileList::open_no_create);

      info()->set_flags(DownloadInfo::flag_active);
      m_chunk_list.set_flags(ChunkList::flag_active);
    };
  m_context.do_stop_storage = [this] {
      info()->unset_flags(DownloadInfo::flag_active);
      m_chunk_list.unset_flags(ChunkList::flag_active);
    };
  m_context.do_close_storage = [this] {
      m_file_list.close();
      m_protocol->chunk_statistics()->clear();
      m_chunk_list.clear();
    };
  m_context.do_release_chunk = [this](ChunkHandle* handle) { m_chunk_list.release(handle, ChunkList::release_default); };

  m_context.get_chunk = [this](uint32_t index, bool writable) {
      if (writable)
        return m_chunk_list.get(index, ChunkList::get_not_hashing | ChunkList::get_writable);

      return m_chunk_list.get(index, ChunkList::get_not_hashing);
    };
  m_context.get_chunk_index_size = [this](uint32_t index) { return m_file_list.chunk_index_size(index); };
  m_context.get_chunk_size       = [this] { return m_file_list.chunk_size(); };
  m_context.get_completed_bytes  = [this] { return m_file_list.completed_bytes(); };
  m_context.get_size_bytes       = [this] { return m_file_list.size_bytes(); };

  m_context.set_metadata_size = [this](size_t size) { set_metadata_size(size); };

  m_chunk_list.slot_create_chunk() = [this](uint32_t index, int prot) {
      return m_file_list.create_chunk_index(index, prot);
    };
  m_chunk_list.slot_create_hashing_chunk() = [this](uint32_t index, int prot) {
      return m_file_list.create_hashing_chunk_index(index, prot);
    };
  m_chunk_list.slot_free_diskspace() = [this](FileList::cache_list& cache) {
      return m_file_list.free_diskspace(cache);
    };
  m_chunk_list.slot_storage_error() = [this](const auto& str) { m_protocol->receive_storage_error(str); };
  m_protocol->delegator()->slot_chunk_size() = [this](auto index) {
      return m_file_list.chunk_request_size(index, Delegator::block_size);
    };

  m_context.do_open.emplace_back([this](uint32_t) { m_protocol->open(FileList::open_no_create, m_file_list); });

  m_file_list.register_events(&m_context);
  m_chunk_list.set_data(data());

  m_protocol->tracker_list()->register_events(&m_context);
  m_protocol->tracker_list()->set_info(info());
}

DownloadCore::~DownloadCore() {
  assert(m_cleaned && "DownloadCore destroyed without cleanup.");
}

void
DownloadCore::cleanup() {
  if (info()->is_active())
    m_protocol->stop();

  if (info()->is_open())
    close();

  DownloadContext::dispatch(m_context.do_cleanup);

  m_cleaned = true;
}

void
DownloadCore::initialize(const std::string& hash, const std::string& id, uint32_t tracker_key) {
  char hash_obfuscated[20];
  sha1_salt("req2", 4, hash.c_str(), hash.length(), hash_obfuscated);

  info()->mutable_hash().assign(hash.c_str());
  info()->mutable_hash_obfuscated().assign(hash_obfuscated);

  info()->mutable_local_id().assign(id.c_str());

  info()->slot_left()      = [this] { return m_file_list.left_bytes(); };
  info()->slot_completed() = [this] { return m_file_list.completed_bytes(); };

  file_list()->mutable_data()->mutable_hash().assign(hash.c_str());

  m_protocol->tracker_list()->set_key(tracker_key);

  // Hash cleanup must be registered before storage sync and protocol close.
  m_hash_checker = std::make_unique<data::HashChecker>(&m_chunk_list, hash_queue(), m_hash, &m_context);

  m_hash_checker->slot_hash_done() = [this](const auto& h, bool matches) {
      receive_chunk_hash_done(h, matches);
    };
  m_hash_checker->slot_chunk_completed() = [this](auto index) {
      m_file_list.mark_completed(index);
    };
  m_hash_checker->slot_checked() = [this] {
      receive_initial_hash();
    };

  m_chunk_list.register_events(&m_context);
  m_protocol->register_events(m_file_list);

  m_protocol->tracker_list()->initialize_controller(&m_context);
}

void
DownloadCore::set_metadata_size(size_t size) {
  if (info()->is_meta_download()) {
    if (size == 0 || size > (1 << 26))
      throw communication_error("Peer-supplied invalid metadata size.");

    if (m_file_list.size_bytes() < 2)
      m_file_list.reset_filesize(size);
    else if (size != m_file_list.size_bytes())
      throw communication_error("Peer-supplied metadata size mismatch.");

  } else {
    if (info()->metadata_size() && info()->metadata_size() != size)
      throw communication_error("Peer-supplied metadata size mismatch.");
  }

  info()->set_metadata_size(size);
}

void
DownloadCore::close() {
  DownloadContext::dispatch(m_context.do_close);
  DownloadContext::dispatch(m_context.do_close_final);
}

void
DownloadCore::update_priorities() {
  m_file_list.update_priorities();
  m_protocol->receive_update_priorities();
}

void
DownloadCore::receive_initial_hash() {
  if (info()->is_active())
    throw internal_error("DownloadCore::receive_initial_hash() but we're in a bad state.");

  if (!m_hash_checker->is_checking()) {
    auto lifetime = m_context.lifetime();
    m_protocol->receive_storage_error("Hash checker was unable to map chunk: " + std::string(std::strerror(m_hash_checker->error_number())));

    if (lifetime.expired())
      return;

  } else {
    m_hash_checker->confirm_checked();

    if (hash_queue()->has(data()))
      throw internal_error("DownloadCore::receive_initial_hash() found a chunk in the HashQueue.");

    m_protocol->receive_initial_hash();
    update_priorities();
  }

  if (data()->slot_initial_hash())
    data()->slot_initial_hash()();
}

void
DownloadCore::receive_chunk_hash_done(const ChunkHandle& handle, bool matches) {
  if (data()->untouched_bitfield()->get(handle.index()))
    throw internal_error("DownloadCore::receive_chunk_hash_done() received a chunk that isn't set in ChunkSelector.");

  bool was_partial = data()->wanted_chunks() != 0;

  if (matches)
    m_file_list.mark_completed(handle.index());

  m_protocol->receive_chunk_hash_done(handle, matches, was_partial);
}

void
DownloadCore::receive_tick(uint32_t ticks) {
  uintptr_t address = reinterpret_cast<uintptr_t>(this);
  uint32_t offset   = ((address >> 4) ^ (address >> 12) ^ (address >> 20)) % 120;
  DownloadContext::dispatch(m_context.do_tick, ticks + offset);
}

} // namespace torrent::download

#include "config.h"

#include "download/download_protocol.h"

#include <algorithm>
#include <cassert>
#include <cstring>

#include "manager.h"
#include "data/chunk_list.h"
#include "data/hash_queue.h"
#include "data/hash_checker.h"
#include "download/available_list.h"
#include "download/chunk_selector.h"
#include "download/chunk_statistics.h"
#include "download/download_context.h"
#include "download/download_core.h"
#include "download/layer_requests.h"
#include "download/peer_exchange.h"
#include "download/piece_layers.h"
#include "download/stall_watch.h"
#include "protocol/handshake_manager.h"
#include "protocol/initial_seed.h"
#include "protocol/peer_connection_base.h"
#include "protocol/peer_factory.h"
#include "torrent/download/download.h"
#include "torrent/exceptions.h"
#include "torrent/throttle.h"
#include "torrent/data/file.h"
#include "torrent/data/file_list.h"
#include "torrent/download/choke_queue.h"
#include "torrent/download_info.h"
#include "torrent/ext/chrono.h"
#include "torrent/peer/connection_list.h"
#include "torrent/runtime/download_manager.h"
#include "torrent/peer/peer.h"
#include "torrent/peer/peer_info.h"
#include "torrent/runtime/network_config.h"
#include "torrent/runtime/socket_manager.h"
#include "torrent/tracker/manager.h"
#include "torrent/utils/functional.h"
#include "torrent/utils/log.h"
#include "tracker/thread_tracker.h"
#include "tracker/tracker_controller.h"
#include "tracker/tracker_list.h"

#define LT_LOG_STORAGE_ERRORS(log_fmt, ...)                             \
  lt_log_print_hash(LOG_PROTOCOL_STORAGE_ERRORS, this->info()->hash(), "storage_errors : " log_fmt, __VA_ARGS__);
#define LT_LOG_DEBUG(log_fmt, ...)                                     \
  lt_log_print_hash(LOG_TORRENT_DEBUG, this->info()->hash(), "download : " log_fmt, __VA_ARGS__);

namespace torrent {

DownloadProtocol::DownloadProtocol(download::DownloadContext* context)
  : m_context(context),
    m_info(std::make_unique<DownloadInfo>()),
    m_tracker_list(std::make_unique<TrackerList>()),

    m_chunk_list(std::make_unique<ChunkList>()),
    m_chunk_selector(std::make_unique<ChunkSelector>(file_list()->mutable_data())),
    m_chunk_statistics(std::make_unique<ChunkStatistics>()),
    m_connection_list(std::make_unique<ConnectionList>(this)),
    m_peer_list(context, info()) {

  m_context->do_tick.insert(m_context->do_tick.begin(), [this](uint32_t) {
      if (!info()->is_active())
        return;

      if (file_list()->is_done())
        info()->set_seeding_duration(info()->seeding_duration() + Manager::tick_interval);
      else
        info()->set_downloading_duration(info()->downloading_duration() + Manager::tick_interval);

      if (info()->up_rate()->rate() != 0 || info()->down_rate()->rate() != 0)
        info()->set_last_active_time(this_thread::cached_seconds());
    });

  m_context->do_tick.emplace_back([this](uint32_t) {
      if (!info()->is_open())
        return;

      update_idle_peers();
      send_layer_requests();
    });
  m_peer_exchange = std::make_unique<download::PeerExchange>(context, info(), connection_list(), peer_list());

  // Keepalives must follow peer exchange.
  m_connection_list->register_events(context);
  m_tracker_list->register_events(context);
  m_context->do_cleanup.emplace_back([this] {
      if (!m_tracker_controller.is_valid())
        return;

      m_tracker_controller.close();
      tracker_thread::manager()->remove_controller(m_tracker_controller);
      m_tracker_controller.get_shared().reset();
    });

  m_context->do_tick.emplace_back([this](uint32_t) {
      if (!info()->is_open())
        return;

      m_have_queue.erase(std::find_if(m_have_queue.rbegin(), m_have_queue.rend(), [](auto& p) {
            return this_thread::cached_time() - 600s < p.first;
          }).base(),
          m_have_queue.end());

      receive_connect_peers();
    });

  m_context->do_open.emplace_back([this](uint32_t) { open(FileList::open_no_create); });
  m_file_list.register_events(context);
  m_context->do_start.emplace_back([this](int flags) { start(flags); });
  m_context->do_stop.emplace_back([this](uint32_t) { stop(); });

  m_info->set_load_date(ext::cast_seconds(ext::time_since_epoch()).count());

  // Only set trivial values here, the rest is done in download::DownloadCore.

  m_delegator.slot_chunk_find() = [this](auto pc) { return m_chunk_selector->find(pc); };
  m_delegator.slot_chunk_find_wanted() = [this](uint32_t index) { return m_chunk_selector->find_wanted(index); };
  m_delegator.slot_chunk_size() = [this](auto i) { return file_list()->chunk_request_size(i, Delegator::block_size); };

  m_delegator.transfer_list()->slot_canceled()  = [this](auto i) { m_chunk_selector->not_using_index(i); };
  m_delegator.transfer_list()->slot_queued()    = [this](auto i) { m_chunk_selector->using_index(i); };
  m_delegator.transfer_list()->slot_completed() = [this](auto i) { receive_chunk_done(i); };
  m_delegator.transfer_list()->slot_corrupt()   = [this](auto i) { receive_corrupt_chunk(i); };

  m_task_tracker_request.slot() = [this] { receive_tracker_request(); };

  m_chunk_list->set_data(file_list()->mutable_data());

  m_chunk_list->slot_create_chunk() = [this](uint32_t index, int prot) {
      return file_list()->create_chunk_index(index, prot);
    };
  m_chunk_list->slot_create_hashing_chunk() = [this](uint32_t index, int prot) {
      return file_list()->create_hashing_chunk_index(index, prot);
    };
  m_chunk_list->slot_free_diskspace() = [this](FileList::cache_list& cache) {
      return file_list()->free_diskspace(cache);
    };
  m_chunk_list->slot_storage_error() = [this](const auto& str) { receive_storage_error(str); };
}

DownloadProtocol::~DownloadProtocol() {
  assert(!m_task_tracker_request.is_scheduled() && "DownloadProtocol::~DownloadProtocol(): m_task_tracker_request is scheduled.");

  assert(m_info->size_pex() == 0 && "DownloadProtocol::~DownloadProtocol(): m_info->size_pex() != 0.");
}

void
DownloadProtocol::post_initialize() {
  m_chunk_list->register_events(m_context);
  m_context->do_close.emplace_back([this] { close(); });
  m_context->do_close_final.emplace_back([this] {
      main_thread::cancel_callbacks({m_callback_download_done, m_callback_partial_state, m_callback_disconnect_peers});
    });

  auto tc = std::make_shared<TrackerController>(m_tracker_list.get(), m_context, info(), file_list());

  tc->slot_success() = [this](auto* addresses) {
      uint32_t inserted = peer_list()->insert_available(addresses);
      receive_connect_peers();
      receive_tracker_success();
      utils::slot_list_call(info()->signal_tracker_success());
      return inserted;
    };
  tc->slot_failure() = [this](const auto& message) { utils::slot_list_call(info()->signal_tracker_failed(), message); };

  m_tracker_list->slot_success()          = [tc](const auto& t, auto al)         { return tc->receive_success(t, al); };
  m_tracker_list->slot_failure()          = [tc](const auto& t, const auto& str) { tc->receive_failure(t, str); };
  m_tracker_list->slot_scrape_success()   = [tc](const auto& t)                  { tc->receive_scrape(t); };
  m_tracker_list->slot_new_peers()        = [tc](auto al)                        { return tc->receive_new_peers(al); };
  m_tracker_list->slot_tracker_enabled()  = [tc](const auto& t)                  { tc->receive_tracker_enabled(t); };
  m_tracker_list->slot_tracker_disabled() = [tc](const auto& t)                  { tc->receive_tracker_disabled(t); };

  m_tracker_controller = ThreadTracker::thread_tracker()->tracker_manager()->add_controller(info(), std::move(tc));
}

void
DownloadProtocol::open(int flags) {
  if (info()->is_open())
    throw internal_error("Tried to open a download that is already open");

  // TODO: Move file_list open calls to DownloadProtocol.
  file_list()->open(true, (flags & FileList::open_no_create));

  m_chunk_list->resize(file_list()->size_chunks());
  m_chunk_statistics->initialize(file_list()->size_chunks());

  info()->set_flags(DownloadInfo::flag_open);
}

void
DownloadProtocol::close() {
  if (info()->is_active())
    throw internal_error("Tried to close an active download");

  if (!info()->is_open())
    return;

  info()->unset_flags(DownloadInfo::flag_open);

  // Don't close the tracker manager here else it will cause STOPPED
  // requests to be lost. TODO: Check that this is valid.
//   m_trackerManager->close();

  m_delegator.transfer_list()->clear();

  file_list()->close();

  // Clear the chunklist last as it requires all referenced chunks to
  // be released.
  m_chunk_statistics->clear();
  m_chunk_list->clear();
  m_chunk_selector->cleanup();
}

void DownloadProtocol::start(int flags) {
  if (!info()->is_open())
    throw internal_error("Tried to start a closed download");

  if (info()->is_active())
    throw internal_error("Tried to start an active download");

  if (m_connection_type == download::Download::CONNECTION_INITIAL_SEED) {
    if (file_list()->is_done())
      m_initial_seeding = std::make_unique<InitialSeeding>(this);
    else
      set_connection_type(download::Download::CONNECTION_SEED);
  }

  // Close and clear open files to ensure hashing file/mmap advise is cleared.
  //
  // We should not need to clear chunks after hash checking the whole torrent as those chunk handle
  // references go to zero.
  file_list()->close_all_files();

  // If the FileList::open_no_create flag was not set, our new
  // behavior is to create all zero-length files with
  // flag_queued_create set.
  file_list()->open(false, (flags & ~FileList::open_no_create));

  info()->set_flags(DownloadInfo::flag_active);
  chunk_list()->set_flags(ChunkList::flag_active);

  if (!info()->is_meta_download() && !file_list()->is_done())
    m_stall_watch = std::make_unique<StallWatch>();

  m_delegator.set_aggressive(false);
  update_endgame();

  receive_connect_peers();
}

void
DownloadProtocol::stop() {
  assert(std::this_thread::get_id() == main_thread::thread_id());

  if (!info()->is_active())
    return;

  // Set this early so functions like receive_connect_peers() knows
  // not to eat available peers.
  info()->unset_flags(DownloadInfo::flag_active);
  chunk_list()->unset_flags(ChunkList::flag_active);

  m_context->do_stop_handshakes(this);
  connection_list()->erase_remaining(connection_list()->begin(), ConnectionList::disconnect_available);

  stop_stall_watch();

  m_initial_seeding.reset();

  main_thread::cancel_callback(m_callback_disconnect_peers);
  this_thread::scheduler()->erase(&m_task_tracker_request);

  if (info()->upload_unchoked() != 0 || info()->download_unchoked() != 0)
    throw internal_error("DownloadProtocol::stop(): info()->upload_unchoked() != 0 || info()->download_unchoked() != 0.");
}

void
DownloadProtocol::initial_seeding_done(PeerConnectionBase* pcb) {
  if (m_initial_seeding == nullptr)
    throw internal_error("DownloadProtocol::initial_seeding_done called when not initial seeding.");

  // Close all connections but the currently active one (pcb), that
  // one will be closed by throw close_connection() later.
  //
  // When calling initial_seed()->new_peer(...) the 'pcb' won't be in
  // the connection list, so don't treat it as an error. Make sure to
  // catch close_connection() at the caller of new_peer(...) and just
  // close the filedesc before proceeding as normal.
  auto pcb_itr = std::find(m_connection_list->begin(), m_connection_list->end(), pcb);

  if (pcb_itr != m_connection_list->end()) {
    std::iter_swap(m_connection_list->begin(), pcb_itr);
    m_connection_list->erase_remaining(m_connection_list->begin() + 1, ConnectionList::disconnect_available);
  } else {
    m_connection_list->erase_remaining(m_connection_list->begin(), ConnectionList::disconnect_available);
  }

  // Switch to normal seeding.
  auto download = runtime::download_manager()->find_or_throw(m_info->hash());

  (*download)->main()->m_connection_type = download::Download::CONNECTION_SEED;
  m_connection_list->slot_new_connection(&createPeerConnectionSeed);

  m_initial_seeding.reset();

  // And close the current connection.
  throw close_connection();
}

void
DownloadProtocol::set_connection_type(int type) {
  if (info()->is_meta_download()) {
    connection_list()->slot_new_connection(&createPeerConnectionMetadata);
    return;
  }

  switch (type) {
  case download::Download::CONNECTION_LEECH:
    connection_list()->slot_new_connection(&createPeerConnectionDefault);
    break;
  case download::Download::CONNECTION_SEED:
    connection_list()->slot_new_connection(&createPeerConnectionSeed);
    break;
  case download::Download::CONNECTION_INITIAL_SEED:
    if (info()->is_active() && initial_seeding() == nullptr)
      throw input_error("Can't switch to initial seeding: download is active.");
    connection_list()->slot_new_connection(&createPeerConnectionInitialSeed);
    break;
  default:
    throw input_error("torrent::Download::set_connection_type(...) received an unknown type.");
  }

  m_connection_type = type;
}

void
DownloadProtocol::update_endgame() {
  if (!m_delegator.get_aggressive() &&
      file_list()->completed_chunks() + m_delegator.transfer_list()->size() + 5 >= file_list()->size_chunks())
    m_delegator.set_aggressive(true);
}

void
DownloadProtocol::receive_initial_hash(data::HashChecker* hash_checker, HashQueue* hash_queue) {
  if (info()->is_active())
    throw internal_error("DownloadProtocol::receive_initial_hash() but we're in a bad state.");

  auto* data = file_list()->mutable_data();

  if (!hash_checker->is_checking()) {
    receive_storage_error("Hash checker was unable to map chunk: " + std::string(std::strerror(hash_checker->error_number())));
  } else {
    hash_checker->confirm_checked();

    if (hash_queue->has(data))
      throw internal_error("DownloadProtocol::receive_initial_hash() found a chunk in the HashQueue.");

    chunk_selector()->initialize(chunk_statistics());
    request_missing_layers();
    receive_update_priorities();
  }

  if (data->slot_initial_hash())
    data->slot_initial_hash()();
}

void
DownloadProtocol::receive_chunk_hash_done(const ChunkHandle& handle, bool matches) {
  if (file_list()->mutable_data()->untouched_bitfield()->get(handle.index()))
    throw internal_error("DownloadProtocol::receive_chunk_hash_done() received a chunk that isn't set in ChunkSelector.");

  if (matches) {
    receive_chunk_hash_succeeded(handle);
    return;
  }

  m_delegator.transfer_list()->hash_failed(handle.index(), handle.chunk());
}

void
DownloadProtocol::receive_chunk_hash_succeeded(const ChunkHandle& handle) {
  auto* data = file_list()->mutable_data();
  bool was_partial = data->wanted_chunks() != 0;

  file_list()->mark_completed(handle.index());
  m_delegator.transfer_list()->hash_succeeded(handle.index(), handle.chunk());
  update_endgame();

  if (file_list()->is_done()) {
    main_thread::replace_callback(m_callback_download_done, [this] { file_list()->mutable_data()->call_download_done(); });
    connection_list()->erase_seeders();
    stop_stall_watch();
    info()->mutable_down_rate()->reset_rate();
  } else if (was_partial && data->wanted_chunks() == 0) {
    main_thread::replace_callback(m_callback_partial_state, [this] { file_list()->mutable_data()->call_partially_done(); });
  }

  if (!m_have_queue.empty() && m_have_queue.front().first >= this_thread::cached_time())
    m_have_queue.emplace_front(m_have_queue.front().first + 1us, handle.index());
  else
    m_have_queue.emplace_front(this_thread::cached_time(), handle.index());
}

void
DownloadProtocol::receive_update_priorities() {
  auto* data = file_list()->mutable_data();
  LT_LOG_DEBUG("update priorities : chunks_selected:%" PRIu32 " wanted_chunks:%" PRIu32,
               chunk_selector()->size(), data->wanted_chunks());

  data->mutable_high_priority()->clear();
  data->mutable_normal_priority()->clear();

  for (auto& file : *file_list()) {
    switch (file->priority()) {
    case PRIORITY_NORMAL:
    {
      File::range_type range = file->range();

      if (file->has_flags(File::flag_prioritize_first) && range.first != range.second) {
        data->mutable_high_priority()->insert(range.first, range.first + 1);
        range.first++;
      }

      if (file->has_flags(File::flag_prioritize_last) && range.first != range.second) {
        data->mutable_high_priority()->insert(range.second - 1, range.second);
        range.second--;
      }

      data->mutable_normal_priority()->insert(range);
      break;
    }
    case PRIORITY_HIGH:
      data->mutable_high_priority()->insert(file->range().first, file->range().second);
      break;
    default:
      break;
    }
  }

  bool was_partial = data->wanted_chunks() != 0;

  if (!chunk_selector()->empty()) {
    data->update_wanted_chunks();
    chunk_selector()->update_priorities();
  }

  for (const auto& peer : *connection_list())
    peer->m_ptr()->update_interested();

  if (!info()->is_active() || file_list()->is_done() || was_partial == (data->wanted_chunks() != 0))
    return;

  if (was_partial)
    main_thread::replace_callback(m_callback_partial_state, [this] { file_list()->mutable_data()->call_partially_done(); });
  else
    main_thread::replace_callback(m_callback_partial_state, [this] { file_list()->mutable_data()->call_partially_restarted(); });
}

// The chunks of a file can't be verified without its piece layer, so they are kept from the chunk selector until then.
void
DownloadProtocol::request_missing_layers() {
  m_layer_requests = nullptr;

  if (m_piece_layers == nullptr || m_piece_layers->is_complete() || info()->is_hybrid())
    return;

  const auto* untouched = file_list()->mutable_data()->untouched_bitfield();

  for (const auto& file : m_piece_layers->files()) {
    if (file.has_layer())
      continue;

    for (uint32_t i = file.first_chunk; i < file.first_chunk + file.size_chunks; i++) {
      if (untouched->get(i))
        chunk_selector()->using_index(i);
    }
  }

  m_layer_requests = std::make_unique<LayerRequests>(m_piece_layers.get(), [this](const auto& file) {
      receive_piece_layer(file.first_chunk, file.first_chunk + file.size_chunks);
    });
}

// The connections take the requests that are not waiting for an answer from another peer.
void
DownloadProtocol::send_layer_requests() {
  if (m_layer_requests == nullptr || m_layer_requests->empty())
    return;

  for (const auto& peer : *connection_list())
    peer->m_ptr()->write_insert_poll_safe();
}

void
DownloadProtocol::receive_piece_layer(uint32_t first_chunk, uint32_t last_chunk) {
  LT_LOG_DEBUG("received piece layer : chunks:%" PRIu32 "-%" PRIu32, first_chunk, last_chunk);

  for (uint32_t i = first_chunk; i < last_chunk; i++) {
    if (!file_list()->bitfield()->get(i))
      chunk_selector()->not_using_index(i);
  }

  // The new chunks can be of a file that is not wanted, or be the only ones left.
  chunk_selector()->update_priorities();

  for (const auto& peer : *connection_list())
    peer->m_ptr()->update_interested();
}

void
DownloadProtocol::receive_storage_error(const std::string& str) {
  stop();

  download::DownloadContext::dispatch(m_context->do_close);
  download::DownloadContext::dispatch(m_context->do_close_final);

  m_tracker_controller.disable();
  m_tracker_controller.close();

  LT_LOG_STORAGE_ERRORS("%s", str.c_str());
}

void
DownloadProtocol::receive_chunk_done(unsigned int index) {
  // TODO: Should we unmap the chunk here if we want sequential access?
  ChunkHandle handle = m_chunk_list->get(index, ChunkList::get_hashing);

  if (!handle.is_valid())
    throw storage_error("DownloadState::chunk_done(...) called with an index we couldn't retrieve from storage");

  m_context->do_hash_check_add(handle);
}

void
DownloadProtocol::receive_corrupt_chunk(PeerInfo* peerInfo) {
  peerInfo->set_failed_counter(peerInfo->failed_counter() + 1);

  // Just use some very primitive heuristics here to decide if we're
  // going to disconnect the peer. Also, consider adding a flag so we
  // don't recalculate these things whenever the peer reconnects.

  // That is... non at all ;)

  if (peerInfo->failed_counter() > HandshakeManager::max_failed)
    connection_list()->erase(peerInfo, ConnectionList::disconnect_unwanted);
}

void
DownloadProtocol::add_peer(const sockaddr* sa) {
  if (runtime::network_config()->is_block_outgoing())
    return;

  m_context->do_start_handshake(sa, this);
}

void
DownloadProtocol::receive_connect_peers() {
  if (!info()->is_active())
    return;

  // TODO: Is this actually going to be used?
  AddressList* alist = peer_list()->available_list()->buffer();

  if (!alist->empty()) {
    alist->sort();
    peer_list()->insert_available(alist);
    alist->clear();
  }

  if (runtime::network_config()->is_block_outgoing())
    return;

  // while (!peer_list()->available_list()->empty() &&
  //        manager->connection_manager()->can_connect() &&
  //        connection_list()->size() < connection_list()->min_size() &&
  //        connection_list()->size() + info()->size_handshakes() < connection_list()->max_size()) {

  while (!peer_list()->available_list()->empty()) {
    if (connection_list()->size() >= connection_list()->min_size())
      break;

    if (connection_list()->size() + info()->size_handshakes() >= connection_list()->max_size())
      break;

    if (!runtime::socket_manager()->can_open_socket(runtime::category_generic))
      break;

    auto sa = peer_list()->available_list()->pop_random();

    if (connection_list()->find(&sa.sa) == connection_list()->end())
      m_context->do_start_handshake(&sa.sa, this);
  }
}

void
DownloadProtocol::update_idle_peers() {
  if (m_stall_watch == nullptr)
    return;

  auto idle_timeout = [this](bool stalled) {
    // Below min the download dials by itself, and a small swarm keeps every peer.
    if (connection_list()->size() < connection_list()->min_size())
      return std::chrono::seconds{};

    return stalled ? idle_peer_timeout_stalled : idle_peer_timeout;
  };

  bool stalled = m_stall_watch->update(info()->down_rate()->total());

  info()->change_flags(DownloadInfo::flag_stalled, stalled);
  info()->set_peer_idle_timeout(idle_timeout(stalled));
}

void
DownloadProtocol::stop_stall_watch() {
  info()->unset_flags(DownloadInfo::flag_stalled);
  info()->set_peer_idle_timeout(std::chrono::seconds{});
  m_stall_watch.reset();
}

void
DownloadProtocol::receive_tracker_success() {
  assert(std::this_thread::get_id() == main_thread::thread_id());

  if (!info()->is_active())
    return;

  this_thread::scheduler()->update_wait_for_ceil_seconds(&m_task_tracker_request, 10s);
}

void
DownloadProtocol::receive_tracker_request() {
  if ((info()->is_pex_enabled() && info()->size_pex()) > 0
      || connection_list()->size() + peer_list()->available_list()->size() / 2 >= connection_list()->min_size()) {

    m_tracker_controller.stop_requesting();
    return;
  }

  m_tracker_controller.start_requesting();
}

void
DownloadProtocol::set_piece_layers(std::unique_ptr<PieceLayers> layers) {
  m_piece_layers = std::move(layers);
}

void
DownloadProtocol::set_metadata_size(size_t size) {
  if (m_info->is_meta_download()) {
	if(size == 0 || size > (1 << 26))
		throw communication_error("Peer-supplied invalid metadata size.");

    if (m_file_list.size_bytes() < 2)
      file_list()->reset_filesize(size);
    else if (size != m_file_list.size_bytes())
      throw communication_error("Peer-supplied metadata size mismatch.");

  } else if (m_info->metadata_size() && m_info->metadata_size() != size) {
      throw communication_error("Peer-supplied metadata size mismatch.");
  }

  m_info->set_metadata_size(size);
}

} // namespace torrent

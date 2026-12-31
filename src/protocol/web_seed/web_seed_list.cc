#include "config.h"

#include "protocol/web_seed/web_seed_list.h"

#include <algorithm>
#include <cinttypes>
#include <cstdlib>
#include <cstring>
#include <strings.h>

#include "data/chunk.h"
#include "data/chunk_list.h"
#include "data/chunk_list_node.h"
#include "download/chunk_selector.h"
#include "download/delegator.h"
#include "download/download_context.h"
#include "protocol/web_seed/web_seed.h"
#include "torrent/data/block.h"
#include "torrent/data/block_list.h"
#include "torrent/data/block_transfer.h"
#include "torrent/data/file.h"
#include "torrent/data/file_list.h"
#include "torrent/data/transfer_list.h"
#include "torrent/download_info.h"
#include "torrent/exceptions.h"
#include "torrent/net/http_stack.h"
#include "torrent/rate.h"
#include "torrent/runtime/network_config.h"
#include "torrent/system/callbacks.h"
#include "torrent/utils/log.h"
#include "torrent/utils/string_manip.h"

#define LT_LOG(log_fmt, ...)                                            \
  lt_log_print_hash(LOG_TORRENT_DEBUG, m_context->info->hash(), "web_seed : " log_fmt, __VA_ARGS__);

namespace torrent::download {

// The requests of all downloads, which share the http stack with the trackers.
static uint32_t all_active;

static uint32_t
max_all_active() {
  return std::max(net_thread::http_stack()->max_total_connections() / 2, 1u);
}

WebSeedList::WebSeedList(const FileList& files, ChunkList* chunks, Delegator* delegator,
                         std::vector<std::string> urls, std::vector<std::string> file_paths)
  : m_files(files),
    m_chunks(chunks),
    m_delegator(delegator),
    m_file_paths(std::move(file_paths)) {

  if (m_file_paths.size() != m_files.size_files())
    throw internal_error("WebSeedList::WebSeedList() number of file paths does not match the file list.");

  for (auto& url : urls) {
    auto& seed = m_seeds.emplace_back(std::make_unique<WebSeed>(std::move(url)));

    seed->available.set_size_bits(m_files.size_chunks());
    seed->available.allocate();

    // The throttle calls this while it walks the list of nodes.
    seed->throttle_node.slot_activate() = [this, s = seed.get()] {
        main_thread::callback(s->callback_data, [this, s] {
            s->is_throttled = false;
            receive_data(s);
          });
      };
  }

  m_task_update.slot() = [this] { update(); };
}

WebSeedList::~WebSeedList() {
  stop();
}

void
WebSeedList::register_events(DownloadContext* context) {
  m_context = context;

  context->do_start.emplace_back([this](uint32_t) {
      if (!m_files.is_done())
        start();
    });
  context->do_stop.emplace_back([this](uint32_t) { stop(); });

  // Storage errors and cleanup can close the files without dispatching do_stop.
  context->do_close.insert(context->do_close.begin(), [this] { stop(); });
  context->event_completed.emplace_back([this] { stop(); });
  context->event_priorities_updated.emplace_back([this] { wake(); });
  context->do_handle_corrupt = [this](PeerInfo* peer) { return receive_corrupt(peer); };
}

bool
WebSeedList::is_supported_url(const std::string& url) {
  return strncasecmp(url.c_str(), "http://", 7) == 0 || strncasecmp(url.c_str(), "https://", 8) == 0;
}

std::string
WebSeedList::escape_path_component(const std::string& name) {
  std::string result;

  for (char c : name) {
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
        c == '-' || c == '.' || c == '_' || c == '~') {
      result += c;
    } else {
      result += '%';
      result += utils::value_to_hex1(c);
      result += utils::value_to_hex0(c);
    }
  }

  return result;
}

std::string
WebSeedList::request_url(const WebSeed& seed, uint32_t file_index) const {
  if (seed.url.ends_with('/'))
    return seed.url + m_file_paths.at(file_index);

  // A multi-file torrent has nowhere else to put the path.
  if (m_files.is_multi_file())
    return seed.url + "/" + m_file_paths.at(file_index);

  return seed.url;
}

void
WebSeedList::start() {
  if (m_started)
    return;

  m_started = true;

  for (auto& seed : m_seeds) {
    seed->available.set_all();
    seed->is_disabled = false;
    seed->failures    = 0;
    seed->retry_time  = {};
  }

  wake();
}

void
WebSeedList::stop() {
  if (!m_started)
    return;

  m_started = false;

  this_thread::scheduler()->erase(&m_task_update);

  for (auto& seed : m_seeds) {
    if (seed->is_active)
      deactivate(seed.get());
  }
}

void
WebSeedList::wake() {
  if (m_started)
    this_thread::scheduler()->update_wait_for(&m_task_update, 0us);
}

bool
WebSeedList::receive_corrupt(PeerInfo* peer_info) {
  auto itr = std::find_if(m_seeds.begin(), m_seeds.end(), [peer_info](auto& seed) { return &seed->peer_info == peer_info; });

  if (itr == m_seeds.end())
    return false;

  LT_LOG("disabled, sent corrupt data : %s", (*itr)->url.c_str());

  (*itr)->is_disabled = true;

  if ((*itr)->is_active)
    deactivate(itr->get());

  return true;
}

void
WebSeedList::update() {
  catch_storage_error([this] {
      if (m_files.data()->is_partially_done() || runtime::network_config()->is_block_outgoing())
        return;

      auto now         = this_thread::cached_time();
      auto next_update = decltype(now)::max();

      // Some torrents name hundreds of mirrors, which should share the load.
      auto first = random() % m_seeds.size();

      for (size_t i = 0; i < m_seeds.size(); i++) {
        auto& seed = m_seeds[(first + i) % m_seeds.size()];

        if (seed->is_active || seed->is_disabled)
          continue;

        if (seed->retry_time > now) {
          next_update = std::min(next_update, seed->retry_time);
          continue;
        }

        if (!try_activate(seed.get()))
          next_update = std::min(next_update, now + poll_interval);
      }

      if (next_update != decltype(now)::max())
        this_thread::scheduler()->update_wait_until(&m_task_update, next_update);
    });
}

bool
WebSeedList::try_activate(WebSeed* seed) {
  if (m_active >= max_requests || all_active >= max_all_active())
    return false;

  seed->is_active     = true;
  seed->block_data    = std::make_unique<char[]>(Delegator::block_size);
  seed->throttle_list = m_context->get_download_throttle();

  seed->throttle_node.set_list_iterator(seed->throttle_list->end());
  seed->throttle_list->insert(&seed->throttle_node);

  m_active++;
  all_active++;

  return find_work(seed);
}

void
WebSeedList::deactivate(WebSeed* seed) {
  end_run(seed);

  seed->throttle_list->erase(&seed->throttle_node);
  seed->throttle_list = nullptr;
  seed->block_data.reset();
  seed->is_throttled  = false;
  seed->is_active     = false;

  m_active--;
  all_active--;

  if (m_started && !m_task_update.is_scheduled())
    this_thread::scheduler()->wait_for(&m_task_update, poll_interval);
}

// Returns whether the web seed has a request, and is left inactive if it doesn't.
bool
WebSeedList::find_work(WebSeed* seed) {
  while (select_run(seed)) {
    if (continue_run(seed))
      return true;
  }

  deactivate(seed);
  return false;
}

// A gap is a run of untouched pieces the server has. Prefer the high priority ranges.
std::pair<uint32_t, uint32_t>
WebSeedList::find_longest_gap(const Bitfield& available) const {
  auto* data = m_files.data();

  for (auto* ranges : {data->high_priority(), data->normal_priority()}) {
    std::pair<uint32_t, uint32_t> longest{};

    for (const auto& range : *ranges) {
      uint32_t first = range.first;

      for (uint32_t index = first; index < range.second; ++index) {
        if (!data->untouched_bitfield()->get(index) || !available.get(index)) {
          first = index + 1;
          continue;
        }

        if (index + 1 - first > longest.second - longest.first)
          longest = {first, index + 1};
      }
    }

    if (longest.first != longest.second)
      return longest;
  }

  return {};
}

bool
WebSeedList::select_run(WebSeed* seed) const {
  auto chunk_size = uint64_t{m_files.chunk_size()};

  auto select_blocks = [&](bool aggressive) {
      for (auto* block_list : *m_delegator->transfer_list()) {
        if (!seed->available.get(block_list->index()))
          continue;

        auto is_free_fn = [&](const Block& block) { return is_free(block, aggressive) && block.find(&seed->peer_info) == nullptr; };

        auto first = std::find_if(block_list->begin(), block_list->end(), is_free_fn);

        if (first == block_list->end())
          continue;

        auto last = std::prev(std::find_if_not(first, block_list->end(), is_free_fn));

        seed->position = block_list->index() * chunk_size + first->piece().offset();
        seed->run_end  = block_list->index() * chunk_size + last->piece().offset() + last->piece().length();
        return true;
      }

      return false;
    };

  bool started_first = m_delegator->slot_memory_short()();

  if (started_first && select_blocks(false))
    return true;

  // Start in the first half of the gap so that downloaders can exchange pieces.
  auto gap = find_longest_gap(seed->available);

  if (gap.first != gap.second) {
    auto length = uint64_t{gap.second} - gap.first;
    auto first  = gap.first + random() % ((length + 1) / 2);

    seed->position = first * chunk_size;
    seed->run_end  = std::min(gap.second * chunk_size, m_files.size_bytes());
    return true;
  }

  return (!started_first && select_blocks(false)) || (m_delegator->get_aggressive() && select_blocks(true));
}

// Continues at the current position, and returns false if the run ended without a new request.
bool
WebSeedList::continue_run(WebSeed* seed) {
  static constexpr char zeros[Delegator::block_size]{};

  while (seed->position < seed->run_end) {
    if (!reserve(seed))
      break;

    auto  file_index = file_index_at(seed->position);
    auto* file       = m_files.at(file_index).get();
    auto  end        = std::min(seed->run_end, file->offset() + file->size_bytes());

    if (!file->is_padding()) {
      start_request(seed, file_index, end);
      return true;
    }

    // Servers don't have the padding files.
    write(seed, zeros, std::min<uint64_t>(end - seed->position, block_left(seed->position)));
  }

  end_run(seed);
  return false;
}

void
WebSeedList::end_run(WebSeed* seed) {
  close_request(seed);
  release_reserved(seed);

  if (seed->chunk.is_valid())
    m_chunks->release(&seed->chunk, ChunkList::release_default);

  seed->position = 0;
  seed->run_end  = 0;
}

// The rules peers are given blocks by, see Delegator.
bool
WebSeedList::is_free(const Block& block, bool aggressive) const {
  return !block.is_finished() && (block.is_stalled() || (aggressive && block.size_not_stalled() < 5));
}

// Reserves the block at the current position and those following it in the piece. Returns false if a
// peer has it or if it isn't wanted.
bool
WebSeedList::reserve(WebSeed* seed) {
  auto* transfer_list = m_delegator->transfer_list();

  uint32_t index  = seed->position / m_files.chunk_size();
  uint32_t offset = seed->position % m_files.chunk_size();

  if (offset % Delegator::block_size != 0)
    return true;

  auto itr = transfer_list->find(index);

  if (itr == transfer_list->end()) {
    auto wanted = m_delegator->slot_chunk_find_wanted()(index);

    if (offset != 0 || !seed->available.get(index) || wanted.index == ChunkSelector::invalid_chunk)
      return false;

    itr = transfer_list->insert(Piece(index, 0, m_files.chunk_index_size(index)), Delegator::block_size);

    (*itr)->set_by_seeder(true);
    (*itr)->set_priority(wanted.high ? PRIORITY_HIGH : PRIORITY_NORMAL);
  }

  if (offset >= (*itr)->piece().length())
    return false;

  auto block      = (*itr)->begin() + offset / Delegator::block_size;
  bool aggressive = m_delegator->get_aggressive();

  if (block->find_queued(&seed->peer_info) != nullptr)
    return true;

  auto first = block;

  while (block != (*itr)->end() && is_free(*block, aggressive) && block->insert(&seed->peer_info) != nullptr)
    ++block;

  return block != first;
}

// Only the piece at the current position has blocks reserved.
void
WebSeedList::release_reserved(WebSeed* seed) {
  if (seed->run_end == 0)
    return;

  auto* transfer_list = m_delegator->transfer_list();
  auto  itr           = transfer_list->find(seed->position / m_files.chunk_size());

  if (itr == transfer_list->end())
    return;

  for (auto& block : **itr) {
    auto* transfer = block.find_queued(&seed->peer_info);

    if (transfer != nullptr)
      Block::release(transfer);
  }
}

void
WebSeedList::start_request(WebSeed* seed, uint32_t file_index, uint64_t end) {
  auto* file = m_files.at(file_index).get();
  auto  url  = request_url(*seed, file_index);

  auto offset = seed->position - file->offset();
  auto length = end - seed->position;

  LT_LOG("requesting : %s : offset:%" PRIu64 " length:%" PRIu64, url.c_str(), offset, length);

  seed->request_file   = file_index;
  seed->request_end    = end;
  seed->request_closed = false;
  seed->request_error.clear();

  seed->buffer = std::make_shared<WebSeedBuffer>(max_buffered, [this, seed] {
      main_thread::callback(seed->callback_data, [this, seed]() {
          receive_data(seed);
        });
    });

  seed->http_get = net::HttpGet(url, [buffer = seed->buffer](const char* data, size_t size) {
      return buffer->receive(data, size);
    });

  seed->http_get.set_range(offset, length);
  seed->http_get.set_redirect_only_http_https();
  seed->http_get.set_timeout(stall_timeout.count());

  auto* config = runtime::network_config();

  if (config->is_block_ipv4())
    seed->http_get.use_ipv6();
  else if (config->is_block_ipv6())
    seed->http_get.use_ipv4();
  else if (config->is_prefer_ipv6())
    seed->http_get.prefer_ipv6();
  else
    seed->http_get.prefer_ipv4();

  seed->http_get.add_done_slot(main_thread::thread(), [this, seed]() {
      receive_done(seed);
    });

  seed->http_get.add_failed_slot(main_thread::thread(), [this, seed](const std::string& message) {
      receive_failed(seed, message);
    });

  net_thread::http_stack()->start_get(seed->http_get);
}

void
WebSeedList::close_request(WebSeed* seed) {
  if (seed->buffer == nullptr)
    return;

  seed->buffer->close();
  seed->buffer.reset();

  main_thread::cancel_callback(seed->callback_data);

  seed->http_get.close_and_cancel_callbacks(main_thread::thread());

  seed->received.clear();
  seed->received_position = 0;
}

void
WebSeedList::receive_done(WebSeed* seed) {
  seed->request_closed = true;
  receive_data(seed);
}

void
WebSeedList::receive_failed(WebSeed* seed, const std::string& message) {
  seed->request_closed = true;
  seed->request_error  = message;
  receive_data(seed);
}

void
WebSeedList::receive_data(WebSeed* seed) {
  catch_storage_error([this, seed] {
      while (seed->buffer != nullptr && !seed->is_throttled) {
        if (seed->received_position == seed->received.size()) {
          bool was_paused{};

          seed->received.clear();
          seed->received_position = 0;

          if (!seed->buffer->take(seed->received, was_paused)) {
            if (seed->request_closed)
              process_failure(seed);

            return;
          }

          if (was_paused)
            seed->http_get.resume();
        }

        if (!process_data(seed))
          return;
      }
    });
}

// Returns false when there is nothing more to do for this request, or until the throttle allows more.
bool
WebSeedList::process_data(WebSeed* seed) {
  uint32_t quota = seed->throttle_list->node_quota(&seed->throttle_node);

  if (quota == 0) {
    seed->throttle_list->node_deactivate(&seed->throttle_node);
    seed->is_throttled = true;
    return false;
  }

  uint32_t size = std::min<uint64_t>({quota,
                                      block_left(seed->position),
                                      seed->received.size() - seed->received_position,
                                      seed->request_end - seed->position});

  seed->throttle_list->node_used(&seed->throttle_node, size);

  write(seed, seed->received.data() + seed->received_position, size);
  seed->received_position += size;

  // The next request or run has a buffer of its own.
  if (seed->position == seed->request_end) {
    close_request(seed);

    if (!continue_run(seed))
      find_work(seed);

    return false;
  }

  if (!reserve(seed)) {
    end_run(seed);
    find_work(seed);
    return false;
  }

  return true;
}

// Every request is closed as soon as it has all its data, so one that the server ends has failed.
void
WebSeedList::process_failure(WebSeed* seed) {
  auto status = seed->http_get.failed_status();

  LT_LOG("request failed : %s : %s", request_url(*seed, seed->request_file).c_str(),
         seed->request_error.empty() ? "too little data" : seed->request_error.c_str());

  // The server is fine but doesn't have the file, or has a shorter one.
  if (status == 404 || status == 410 || status == 416) {
    auto range = m_files.at(seed->request_file)->range();

    seed->available.unset_range(range.first, range.second);
    seed->is_disabled = seed->available.is_all_unset();

    end_run(seed);

    if (seed->is_disabled)
      deactivate(seed);
    else
      find_work(seed);

    return;
  }

  seed->retry_time = this_thread::cached_time() + std::min(first_retry * (1 << std::min(seed->failures, 7u)), last_retry);
  seed->failures++;

  deactivate(seed);
}

// The data is never more than what is left of the block.
void
WebSeedList::write(WebSeed* seed, const char* data, uint32_t size) {
  auto     chunk_size = m_files.chunk_size();
  uint32_t index      = seed->position / chunk_size;
  uint32_t offset     = seed->position % chunk_size;

  std::memcpy(seed->block_data.get() + offset % Delegator::block_size, data, size);

  offset += size;

  if (offset % Delegator::block_size == 0 || offset == m_files.chunk_index_size(index))
    finish_block(seed);

  seed->position += size;
}

void
WebSeedList::finish_block(WebSeed* seed) {
  auto* transfer_list = m_delegator->transfer_list();

  uint32_t index       = seed->position / m_files.chunk_size();
  uint32_t offset      = seed->position % m_files.chunk_size();
  uint32_t block_index = offset / Delegator::block_size;

  auto itr = transfer_list->find(index);

  if (itr == transfer_list->end() || block_index >= (*itr)->size())
    return;

  auto& block    = (**itr)[block_index];
  auto* transfer = block.find_queued(&seed->peer_info);

  // A peer was faster.
  if (transfer == nullptr) {
    m_context->info->mutable_skip_rate()->insert(block.piece().length());
    return;
  }

  if (!seed->chunk.is_valid() || seed->chunk.index() != index) {
    if (seed->chunk.is_valid())
      m_chunks->release(&seed->chunk, ChunkList::release_default);

    seed->chunk = m_chunks->get(index, ChunkList::get_flags(ChunkList::get_not_hashing | ChunkList::get_writable));

    if (!seed->chunk.is_valid())
      throw storage_error("File chunk write error: " + std::string(std::strerror(seed->chunk.error_number())));
  }

  seed->chunk.chunk()->from_buffer(seed->block_data.get(), transfer->piece().offset(), transfer->piece().length());
  seed->chunk.object()->set_time_modified(this_thread::cached_time());

  if (!block.transfering(transfer))
    block.change_leader(transfer);

  transfer->adjust_position(transfer->piece().length());

  m_context->info->mutable_down_rate()->insert(transfer->piece().length());
  seed->failures = 0;

  transfer_list->finished(transfer);
}

// Closes the download, after which the web seeds are stopped.
void
WebSeedList::catch_storage_error(const std::function<void()>& fn) {
  try {
    fn();
  } catch (const storage_error& e) {
    m_chunks->slot_storage_error()(e.what());
  }
}

// A piece need not be a multiple of the block size.
uint32_t
WebSeedList::block_left(uint64_t position) const {
  uint32_t offset = position % m_files.chunk_size();

  return std::min(Delegator::block_size - offset % Delegator::block_size, m_files.chunk_size() - offset);
}

uint32_t
WebSeedList::file_index_at(uint64_t position) const {
  // Skips the empty files, as they end where they start.
  auto itr = std::partition_point(m_files.begin(), m_files.end(), [position](auto& file) {
      return file->offset() + file->size_bytes() <= position;
    });

  if (itr == m_files.end())
    throw internal_error("WebSeedList::file_index_at() position is past the last file.");

  return std::distance(m_files.begin(), itr);
}

} // namespace torrent::download

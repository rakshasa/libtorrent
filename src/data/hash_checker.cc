#include "config.h"

#include "hash_checker.h"

#include "data/chunk_list.h"
#include "data/hash_queue.h"
#include "download/download_context.h"
#include "download/piece_layers.h"
#include "torrent/exceptions.h"
#include "torrent/data/download_data.h"
#include "torrent/system/types.h"
#include "torrent/utils/log.h"

#define LT_LOG_DEBUG(log_fmt, ...)                                      \
  lt_log_print_hash(LOG_STORAGE_DEBUG, m_chunk_list->data()->hash(), "hash_checker : " log_fmt, __VA_ARGS__);
#define LT_LOG_EVENTS(log_fmt, ...)                                     \
  lt_log_print_hash(LOG_STORAGE_EVENTS, m_chunk_list->data()->hash(), "hash_checker : " log_fmt, __VA_ARGS__);
#define LT_LOG_ERRORS(log_fmt, ...)                                     \
  lt_log_print_hash(LOG_STORAGE_ERRORS, m_chunk_list->data()->hash(), "hash_checker : " log_fmt, __VA_ARGS__);

namespace torrent::data {

HashChecker::HashChecker(ChunkList* c, HashQueue* hash_queue, const std::string& hashes, const download::PieceLayers* piece_layers, download::DownloadContext* context) :
    m_chunk_list(c),
    m_hash_queue(hash_queue),
    m_hashes(hashes),
    m_piece_layers(piece_layers) {
  m_delay_retry.slot() = [this] { queue(false); };
  context->do_hash_check_add = [this](const ChunkHandle& handle) { check_chunk(handle, false); };
  context->do_open.emplace_back([this](uint32_t) {
      m_ranges.insert(0, m_chunk_list->size());
    });
  context->do_close.emplace_back([this] { clear(); });
  hash_queue->register_events(context, m_chunk_list->data());
}

bool
HashChecker::start(bool try_quick) {
  LT_LOG_EVENTS("start : position:%u size:%zu quick:%u.", m_position, m_chunk_list->size(), try_quick);

  if (m_position == m_chunk_list->size())
    return true;

  if (m_position > 0 || m_chunk_list->empty())
    throw internal_error("HashChecker::start() call failed.");

  m_error_message.clear();
  m_outstanding = 0;

  queue(try_quick);
  return m_position == m_chunk_list->size();
}

void
HashChecker::clear() {
  LT_LOG_EVENTS("clear", 0);

  m_outstanding = -1;
  m_position = 0;
  m_errno = 0;

  main_thread::cancel_callback(m_callback_checked);
  this_thread::scheduler()->erase(&m_delay_retry);
}

bool
HashChecker::is_checked() const {
  // When closed the chunk list is empty. Position can be equal to
  // chunk list for a short while as we have outstanding chunks, so
  // check the latter.
  return !m_chunk_list->empty() && m_position == m_chunk_list->size() && m_outstanding == -1;
}

// After all chunks are checked it won't show as is_checked until
// after this function is called. This allows for the hash done signal
// to be delayed.
void
HashChecker::confirm_checked() {
  LT_LOG_EVENTS("confirmed checked", 0);

  if (m_outstanding != 0)
    throw internal_error("HashChecker::confirm_checked() m_outstanding != 0.");

  m_outstanding = -1;
}

void
HashChecker::receive_chunkdone(uint32_t index) {
  LT_LOG_DEBUG("received chunk done : index:%" PRIu32 " outstanding:%i.", index, m_outstanding);

  if (m_outstanding <= 0)
    throw internal_error("HashChecker::receive_chunkdone() m_outstanding <= 0.");

  // Make sure we call chunkdone before torrentDone has a chance to
  // trigger.
  m_outstanding--;

  queue(false);
}

// Mark unsuccessful checks so that if we have just stopped the
// hash checker it will ensure those pieces get rechecked upon
// restart.
void
HashChecker::receive_chunk_cleared(uint32_t index) {
  LT_LOG_DEBUG("received chunk cleared : index:%" PRIu32 " outstanding:%i.", index, m_outstanding);

  if (m_outstanding <= 0)
    throw internal_error("HashChecker::receive_chunk_cleared() m_outstanding < 0.");

  if (m_ranges.has(index))
    throw internal_error("HashChecker::receive_chunk_cleared() m_ranges.has(index).");

  m_outstanding--;
  m_ranges.insert(index, index + 1);
}

void
HashChecker::queue_checked() {
  main_thread::replace_callback(m_callback_checked, [this] {
      if (m_slot_checked)
        m_slot_checked();
    });
}

void
HashChecker::check_chunk(ChunkHandle handle, bool hashing) {
  auto flags = ChunkList::get_blocking | (hashing ? ChunkList::get_hashing : ChunkList::get_not_hashing);

  uint32_t    index      = handle.index();
  ChunkHandle new_handle = m_chunk_list->get(index, flags);
  m_chunk_list->release(&handle, ChunkList::release_default);

  ChunkHasher hasher;

  if (m_piece_layers != nullptr)
    hasher = MerkleHash(m_piece_layers->chunk_height(index));
  else if (m_sha256)
    hasher = Sha256();

  m_hash_queue->push_back(new_handle, m_chunk_list->data(), [this](auto h, auto hash) { receive_hash_done(h, hash); }, std::move(hasher));
}

void
HashChecker::receive_hash_done(ChunkHandle handle, hash_view hash) {
  if (!handle.is_valid())
    throw internal_error("HashChecker::receive_hash_done() called on an invalid chunk.");

  size_t size     = m_sha256 ? sizeof(sha256_hash) : sha1_hash::size_data;
  auto   expected = hash_view::from_data_no_check(m_hashes.data() + size * handle.index(), size);

  // The hash is not known until the piece layer of the file has been received.
  if (m_piece_layers != nullptr) {
    const char* chunk_hash = m_piece_layers->chunk_hash(handle.index());
    expected = chunk_hash != nullptr ? hash_view::from_data_no_check(chunk_hash, sizeof(sha256_hash)) : hash_view();
  }

  if (is_checking()) {
    if (hash.empty()) {
      receive_chunk_cleared(handle.index());
    } else {
      if (hash == expected)
        m_slot_chunk_completed(handle.index());

      receive_chunkdone(handle.index());
    }

    m_chunk_list->release(&handle, ChunkList::release_dont_log);
    return;
  }

  if (!hash.empty()) {
    if (!is_checked())
      throw internal_error("HashChecker::receive_hash_done() was not expecting a hash.");

    m_slot_hash_done(handle, hash == expected);
  }

  auto* data = m_chunk_list->data();

  if (data->slot_chunk_done())
    data->slot_chunk_done()(handle.object());

  m_chunk_list->release(&handle, ChunkList::release_default);
}

void
HashChecker::queue(bool quick) {
  LT_LOG_EVENTS("queue : position:%u outstanding:%i quick:%u", m_position, m_outstanding, quick);

  if (!is_checking())
    throw internal_error("HashChecker::queue() called but it's not running.");

  while (m_position < m_chunk_list->size()) {
    if (m_outstanding > 10 && m_outstanding * m_chunk_list->chunk_size() > (128 << 20))
      return;

    // Not very efficient, but this is seldomly done.
    auto itr = m_ranges.find(m_position);

    if (itr == m_ranges.end()) {
      m_position = m_chunk_list->size();
      break;
    } else if (m_position < itr->first) {
      m_position = itr->first;
    }

    // Need to do increment later if we're going to support resume
    // hashing a quick hashed torrent.
    ChunkHandle handle = m_chunk_list->get(m_position, ChunkList::get_dont_log | ChunkList::get_hashing);

    if (quick) {
      // We're not actually interested in doing any hashing, so just
      // skip what we know is not possible to hash.
      //
      // If the file does not exist then no valid error number is
      // returned.

      if (m_outstanding != 0)
        throw internal_error("HashChecker::queue() quick hashing but m_outstanding != 0.");

      if (handle.is_valid()) {
        LT_LOG_DEBUG("quick : skip valid handle : position:%u", m_position);
        return m_chunk_list->release(&handle, ChunkList::release_dont_log);
      }

      if (handle.error_number() != 0 && handle.error_number() != ENOENT) {
        LT_LOG_DEBUG("quick : skip invalid handle with non-ENOENT error : position:%u errno:%s",
                    m_position, system::errno_enum(handle.error_number()));
        return;
      }

      m_position++;
      continue;
    }

    // If the error number is not valid, then we've just encountered a
    // file that hasn't be created/resized. Which means we ignore it
    // when doing initial hashing.
    if (handle.error_number() == ENOMEM) {
      LT_LOG_ERRORS("ENOMEM during hash, retrying : position:%u outstanding:%i", m_position, m_outstanding);

      if (m_outstanding == 0)
        this_thread::scheduler()->update_wait_for(&m_delay_retry, std::chrono::milliseconds(100));

      return;
    }

    if (handle.error_number() != 0 && handle.error_number() != ENOENT) {
      if (handle.is_valid())
        throw internal_error("HashChecker::queue() valid handle with error number: " + system::errno_enum_str(handle.error_number()));

      // We wait for all the outstanding chunks to be checked before
      // borking completely, else low-memory devices might not be able
      // to finish the hash check.
      if (m_outstanding != 0)
        return;

      auto error_pos = m_position;

      clear();

      m_errno = handle.error_number();
      m_error_message = "Hash check I/O error at chunk " + std::to_string(error_pos) + ": " + std::strerror(handle.error_number());

      LT_LOG_ERRORS("completed with error : position:%u errno:%s", m_position, system::errno_enum(handle.error_number()));

      queue_checked();
      return;
    }

    m_position++;

    if (!handle.is_valid() && handle.error_number() == 0)
      throw internal_error("HashChecker::queue() invalid handle but no error.");

    // Missing file, skip the hash check.
    if (!handle.is_valid())
      continue;

    check_chunk(handle, true);

    m_outstanding++;
  }

  if (m_outstanding == 0) {
    LT_LOG_EVENTS("completed : position:%u", m_position);

    queue_checked();
  }
}

} // namespace torrent::data

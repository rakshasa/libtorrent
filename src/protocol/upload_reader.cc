#include "config.h"

#include "protocol/upload_reader.h"

#include <algorithm>
#include <iterator>
#include <vector>

#include "data/chunk_list.h"
#include "torrent/exceptions.h"
#include "torrent/runtime/memory_manager.h"
#include "torrent/system/callbacks.h"

namespace torrent {

// The peer may have sent any offset and length, so don't add them up before they are checked. A block
// that is in a read is a valid one.
bool
UploadReader::Read::contains(const Piece& block) const {
  return
    block.index() == chunk.index() &&
    block.offset() >= first &&
    block.offset() < last &&
    block.length() != 0 &&
    block.length() <= last - block.offset();
}

bool
UploadReader::Read::can_append(const Piece& block) const {
  return
    !is_submitted() &&
    block.index() == chunk.index() &&
    block.offset() == last &&
    block.offset() + block.length() - first <= max_read_length;
}

bool
UploadReader::Read::is_submitted() const {
  return time_submitted != 0us;
}

bool
UploadReader::Read::is_finished() const {
  return task == nullptr;
}

UploadReader::UploadReader()
  : m_lifetime_keeper(std::make_shared<int>(0)) {
}

UploadReader::~UploadReader() {
  clear();
}

void
UploadReader::initialize(ChunkList* chunk_list, system::ThreadPool* chunk_read_pool) {
  if (!m_reads.empty())
    throw internal_error("UploadReader::initialize(...) called with reads in progress.");

  m_chunk_list      = chunk_list;
  m_chunk_read_pool = chunk_read_pool;
}

bool
UploadReader::is_next_block_ready(const request_queue_type& requested_blocks) {
  const auto& next_block = requested_blocks.front();

  // As long as the peer is being sent the first of several reads, the ones after it keep the disk
  // busy and there is no need to go through the queue again.
  if (m_reads.size() < 2 || !m_reads.front().contains(next_block))
    read_ahead(requested_blocks);

  auto* read = find_read(next_block);

  if (read != nullptr && read->is_finished())
    repeat_read_if_dropped(*read, next_block);

  if (read == nullptr || read->is_finished()) {
    m_read_id_waited_for = 0;
    return true;
  }

  m_read_id_waited_for = read->id;
  return false;
}

void
UploadReader::clear() {
  for (auto& read : m_reads)
    release_read(read);

  m_reads.clear();
  m_last_added         = Piece();
  m_requested_length   = 0;
  m_read_id_waited_for = 0;
}

UploadReader::Read*
UploadReader::find_read(const Piece& block) {
  auto itr = std::find_if(m_reads.begin(), m_reads.end(), [&block](const auto& read) { return read.contains(block); });

  if (itr == m_reads.end())
    return nullptr;

  return &*itr;
}

void
UploadReader::read_ahead(const request_queue_type& requested_blocks) {
  const auto& next_block = requested_blocks.front();

  // Release these after the new ones are added, those are often in the same chunk.
  std::vector<Read> unused_reads;

  auto remove_front = [this, &unused_reads]() {
      m_requested_length -= m_reads.front().requested_length;

      unused_reads.push_back(std::move(m_reads.front()));
      m_reads.pop_front();
    };

  while (!m_reads.empty() &&
         !m_reads.front().contains(next_block) &&
         requested_blocks.find(m_reads.front().last_requested) == requested_blocks.end())
    remove_front();

  // Start over if the peer cancelled the last block of a read, but not the ones before it.
  if (find_read(next_block) == nullptr) {
    while (!m_reads.empty())
      remove_front();

    m_last_added = Piece();
  }

  auto first_new = m_reads.size();
  auto itr       = requested_blocks.find(m_last_added);

  itr = itr != requested_blocks.end() ? std::next(itr) : requested_blocks.begin();

  while (itr != requested_blocks.end() && m_requested_length < max_requested_bytes_ahead && add_block(*itr))
    m_last_added = *itr++;

  for (auto& read : unused_reads)
    release_read(read);

  for (auto i = first_new; i < m_reads.size(); i++)
    submit_read(m_reads[i]);
}

// Returns false if neither this block nor the ones after it should be read yet.
bool
UploadReader::add_block(const Piece& block) {
  auto itr = std::find_if(m_reads.rbegin(), m_reads.rend(), [&block](const auto& read) {
      return read.contains(block) || read.can_append(block);
    });

  if (itr != m_reads.rend() && itr->contains(block)) {
    itr->last_requested = block;
    return true;
  }

  if (!m_slot_is_valid_block(block))
    return false;

  if (itr != m_reads.rend()) {
    itr->last             += block.length();
    itr->last_requested    = block;
    itr->requested_length += block.length();

    m_requested_length += block.length();
    return true;
  }

  // The next block is always read.
  if (!m_reads.empty() && (m_reads.size() >= max_reads_ahead || !can_map_chunk_ahead(block.index())))
    return false;

  auto chunk = m_chunk_list->get(block.index(), ChunkList::get_not_hashing);

  if (!chunk.is_valid())
    return false;

  m_reads.push_back(Read{chunk, block.offset(), block.offset() + block.length(), block, block.length(), nullptr});
  m_requested_length += block.length();
  return true;
}

void
UploadReader::submit_read(Read& read) {
  auto* chunk = read.chunk.chunk();

  read.time_submitted = this_thread::cached_time();
  read.task           = nullptr;
  read.id             = ++m_last_read_id;

  if (chunk->is_incore(read.first, read.last - read.first))
    return;

  read.last = std::max(read.last, std::min(read.first + m_min_read_length, chunk->chunk_size()));

  // Called in the thread that has read it, where only the main thread's callback queue may be used.
  auto slot_finished = [this, read_id = read.id, lifetime_keeper = std::weak_ptr<void>(m_lifetime_keeper)]() {
      main_thread::callback([this, read_id, lifetime_keeper]() {
          if (!lifetime_keeper.expired())
            receive_read_finished(read_id);
        });
    };

  read.task = std::make_shared<ChunkReadTask>(chunk, read.first, read.last - read.first, std::move(slot_finished));

  if (!m_chunk_read_pool->add_task(read.task))
    read.task = nullptr;
}

void
UploadReader::repeat_read_if_dropped(Read& read, const Piece& block) {
  if (this_thread::cached_time() - read.time_submitted < max_unchecked_read_age)
    return;

  if (read.chunk.chunk()->is_incore(block.offset(), block.length()))
    return;

  read.first = block.offset();
  submit_read(read);
}

void
UploadReader::release_read(Read& read) {
  // Without the task the pool doesn't start the read.
  read.task = nullptr;

  m_chunk_list->release(&read.chunk, ChunkList::release_default);
}

// Reading ahead must not use up the memory that downloads need for their chunks.
bool
UploadReader::can_map_chunk_ahead(uint32_t chunk_index) const {
  auto* memory_manager = runtime::memory_manager();

  return
    (*m_chunk_list)[chunk_index].is_valid() ||
    memory_manager->memory_usage() + m_chunk_list->chunk_size() <= memory_manager->max_memory_usage() / 2;
}

void
UploadReader::receive_read_finished(uint64_t read_id) {
  auto itr = std::find_if(m_reads.begin(), m_reads.end(), [read_id](const auto& read) { return read.id == read_id; });

  if (itr == m_reads.end())
    return;

  itr->task = nullptr;

  if (read_id != m_read_id_waited_for)
    return;

  m_read_id_waited_for = 0;

  // The callback can destroy this reader.
  auto slot = m_slot_next_block_ready;
  slot();
}

} // namespace torrent
